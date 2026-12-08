#include "cabbird/plugin_support/spatial.hpp"
#include "cabbird/sdk/il2cpp.hpp"
#include "cabbird/sdk/services/unity_metadata.h"
#include "cabbird/sdk/services/ui_resources.h"
#include "cabbird/sdk/services/unity.h"
#include "cabbird/sdk/services/player_motion.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <ctime>
#include <fstream>
#include <filesystem>
#include <iterator>
#include <cstdint>
#include <cstring>
#include <cctype>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace {
using namespace cabbird::plugins;
using cabbird::sdk::StringView;
using cabbird::sdk::il2cpp::Context;
using Object = CabbirdIl2CppObjectV1;
using Method = CabbirdMethodInfoV1;
using Field = CabbirdFieldInfoV1;
using FieldSetValue = void (*)(Object*, Field*, void*);
using ClassGetFields = Field* (*)(CabbirdIl2CppClassV1*, void**);
using FieldGetName = const char* (*)(Field*);
using FieldGetOffset = std::size_t (*)(Field*);
using ClassFromType = CabbirdIl2CppClassV1* (*)(const CabbirdIl2CppTypeV1*);

constexpr auto kPluginId = "cabbird.kibo-egg-markers";
constexpr auto kConfigId = "kibo-egg-markers";
constexpr auto kWorldType = "Lens.Gameplay.Modules.Azur.AzurWorld";
constexpr auto kSceneType = "Azur.Gameplay.World.Service.SceneService";
constexpr auto kMapType = "Azur.Gameplay.World.Service.Map.MapService";
constexpr auto kMapManagerType = "Azur.Gameplay.World.WorldMapMgr";
constexpr auto kObjectType = "Lens.Gameplay.Modules.Azur.EWorldObjectType";
constexpr auto kIntList = "System.Collections.Generic.List<System.Int32>";
constexpr auto kMapRowType = "Azur.Gameplay.Table.TDWorldmap";
constexpr auto kSpawnerType = "Azur.Gameplay.Table.TDWorldSpawner";
constexpr auto kLangType = "Lens.Gameplay.Modules.BigWorld.Config.LangString";

struct Vec3 {
    float x{}, y{}, z{};
};
struct Quat {
    float x{}, y{}, z{}, w{1.0f};
};
// Managed AttachInfo layout: Transform, string, Vector3, Quaternion, bool.
struct AttachInfo {
    Object* target{};
    Object* boneName{};
    Vec3 posOffset{};
    Quat rotOffset{};
    bool autoDestroy{};
    std::array<std::byte, 3> padding{};
};

enum class Call : std::size_t {
    World, WorldId, Scene, MapManager, Prepared,
    ObjectsWorld, ObjectsLocal, ObjectsClient, CreatePosition, Complete, Active, Dynamic, ServerComplete,
    MapTable, RowId, RowCity, RowPosition, RowSpawner,
    SpawnerTable, SpawnerName, SpawnerValue,
    Camera, Project, PixelWidth, PixelHeight, WorldToCamera, GuideManager, GuideUpdate, HudManager, RegisterHud,
    RegisterHudAttach, UnregisterHud, HudConfig, HudRoot,
    GuideAdd, GuideRemove, VarListGet, VarListAddInt, DynamicObjectsList, DynamicObjectsSet,
    InteractManager, InteractHost, InteractEntity, InteractGuid, InteractSid, InteractEnabled,
    InteractCanTrigger, InteractAction, InteractPosition, InteractTrigger, InteractClick, EnumParse,
    PageShowed, PageOpening, PageClose, PageGet, PageTop, PageSystemEsc, CutinCloseTag,
    CutinCloseName, FindCutin, FindCutins, FindAllCutins,
    Count
};

// Deliberately POD. The host maps plugins without running CRT static
// initializers: a std::initializer_list backing array here would stay zeroed
// and Bind() would run strlen(nullptr) on the first shape parameter.
struct Shape {
    const char* namespaze;
    const char* klass;
    const char* method;
    const char* result;
    bool isStatic{};
    bool optional{};
    std::uint32_t parameterCount{};
    const char* parameters[8]{};
};

// All identifiers below are managed runtime names matched exactly against the
// installed game assembly. They are compatibility data, not user-visible text.
constexpr Shape kShapes[] = {
    {"Lens.Gameplay.Modules.Azur", "AzurWorld", "get_Instance", kWorldType, true},
    {"Lens.Gameplay.Modules.Azur", "AzurWorld", "get_CurWorldId", "System.Int32"},
    {"Lens.Gameplay.Modules.Azur", "AzurWorld", "get_service", kSceneType, true},
    {"Lens.Gameplay.Modules.Azur", "AzurWorld", "get_WorldMapMgr", kMapManagerType, true},
    {"Azur.Gameplay.World.Service.Map", "MapService", "get_IsScenePrepared", "System.Boolean", false, true},
    {"Azur.Gameplay.World.Service.Map", "MapService", "GetObjectsIdByType", kIntList, false, true, 2,
        {"System.Int32", kObjectType}},
    {"Azur.Gameplay.World.Service.Map", "MapService", "GetObjectsIdByType", kIntList, false, true, 1,
        {kObjectType}},
    {"Azur.Gameplay.World.Service.Map", "LocalMap", "GetObjectsIdByType", kIntList, false, true, 1,
        {kObjectType}},
    {"Azur.Gameplay.World", "WorldMapMgr", "GetWorldMapCreatePos", "System.Boolean", false, true, 2,
        {"System.Int32", "UnityEngine.Vector3&"}},
    {"Azur.Gameplay.World.Service.Map", "MapService", "IsObjectComplete", "System.Boolean", false, true, 1,
        {"System.Int32"}},
    {"Azur.Gameplay.World.Service.Map", "MapService", "IsObjectActive", "System.Boolean", false, true, 1,
        {"System.Int32"}},
    {"Azur.Gameplay.World.Service.Map", "MapService", "GetDynamicData",
        "Azur.Gameplay.Table.WorldMapObjCfgData", false, true, 1, {"System.Int32"}},
    {"Azur.Gameplay.World.Service.Map", "ServerMap", "GetObjectServerCompleteState",
        "Azur.Gameplay.World.Service.Map.EObjectServerCompleteState", false, true, 1,
        {"System.Int32"}},
    {"Azur.Gameplay.Table", "TDWorldmapTable", "GetData", kMapRowType, true, true, 2,
        {"System.Int32", "System.Int32"}},
    {"Azur.Gameplay.Table", "TDWorldmap", "get_id", "System.Int32", false, true},
    {"Azur.Gameplay.Table", "TDWorldmap", "get_cityId", "System.Int32", false, true},
    {"Azur.Gameplay.Table", "TDWorldmap", "get_Position", "UnityEngine.Vector3", false, true},
    {"Azur.Gameplay.Table", "TDWorldmap", "get_spawnerId", "System.Int32", false, true},
    {"Azur.Gameplay.Table", "TDWorldSpawnerTable", "GetData", kSpawnerType, true, true, 2,
        {"System.Int32", "System.Boolean"}},
    {"Azur.Gameplay.Table", "TDWorldSpawner", "get_name", kLangType, false, true},
    {"Lens.Gameplay.Modules.BigWorld.Config", "LangString", "get_value", "System.String", false, true},
    {"UnityEngine", "Camera", "get_main", "UnityEngine.Camera", true, true},
    {"UnityEngine", "Camera", "WorldToScreenPoint", "UnityEngine.Vector3", false, true, 1,
        {"UnityEngine.Vector3"}},
    {"UnityEngine", "Camera", "get_pixelWidth", "System.Int32", false, true},
    {"UnityEngine", "Camera", "get_pixelHeight", "System.Int32", false, true},
    {"UnityEngine", "Camera", "get_worldToCameraMatrix", "UnityEngine.Matrix4x4", false, true},
    {"Lens.Gameplay.Modules.Azur", "AzurWorld", "get_ScreenGuideMgr",
        "Lens.Gameplay.Modules.ScreenGuide.ScreenGuideManager", true, true},
    {"Lens.Gameplay.Modules.ScreenGuide", "ScreenGuideManager", "DispatchItemsUpdate",
        "Cysharp.Threading.Tasks.UniTask", false, true},
    {"Lens.Gameplay.Modules.Azur", "AzurWorld", "get_HUDMgr",
        "Lens.Gameplay.Modules.Azur.WorldHud.WorldHudManager", true, true},
    {"Lens.Gameplay.Modules.Azur.WorldHud", "WorldHudManager", "RegisterHud", "System.Int32", false, true, 7,
        {"Lens.Gameplay.Modules.Azur.WorldHud.WorldHudDefine.EWorldHudType", "UnityEngine.Vector3",
         "UnityEngine.Quaternion", "Lens.Gameplay.Modules.Azur.WorldHud.WorldHudDefine.IUserTokenData",
         "UnityEngine.Transform", "System.Int32", "System.Boolean"}},
    {"Lens.Gameplay.Modules.Azur.WorldHud", "WorldHudManager", "RegisterHud", "System.Int32", false, true, 5,
        {"Lens.Gameplay.Modules.Azur.WorldHud.WorldHudDefine.EWorldHudType",
         "Lens.Gameplay.Modules.Azur.WorldHud.AttachInfo",
         "Lens.Gameplay.Modules.Azur.WorldHud.WorldHudDefine.IUserTokenData",
         "System.Int32", "YooAsset.LoadPriority"}},
    {"Lens.Gameplay.Modules.Azur.WorldHud", "WorldHudManager", "UnregisterHud", "System.Boolean", false, true, 2,
        {"System.Int32", "System.Boolean"}},
    {"Lens.Gameplay.Modules.Azur.WorldHud", "WorldHudManager", "GetHudConfig",
        "Azur.Gameplay.Table.TDWorldHud", false, true, 1, {"System.Int32"}},
    {"Lens.Gameplay.Modules.Azur.WorldHud", "WorldHudManager", "GetDefaultRoot",
        "UnityEngine.GameObject", false, true, 0},
    {"Lens.Gameplay.Modules.ScreenGuide", "ScreenGuideManager", "AddGuideItem",
        "Lens.Gameplay.Modules.ScreenGuide.ScreenGuideBaseItem", false, true, 4,
        {"Lens.Gameplay.Modules.ScreenGuide.EScreenGuideLogicType", "Azur.Gameplay.Core.VarList",
         "Lens.Gameplay.Modules.ScreenGuide.EScreenGuideShowFlag",
         "Lens.Gameplay.Modules.ScreenGuide.EGuideIconType"}},
    {"Lens.Gameplay.Modules.ScreenGuide", "ScreenGuideManager", "RemoveItem", "System.Void", false, true, 1,
        {"System.Int32"}},
    {"Azur.Gameplay.Core", "VarList", "Get", "Azur.Gameplay.Core.VarList", true, true},
    {"Azur.Gameplay.Core", "VarList", "AddInt", "Azur.Gameplay.Core.VarList", false, true, 1,
        {"System.Int32"}},
    {"Azur.Gameplay.World.Service.Map", "MapService", "GetDynamicObjects",
        "System.Collections.Generic.List<System.Int32>", false, true},
    {"Azur.Gameplay.World.Service.Map", "MapService", "GetDynamicObjects",
        "System.Collections.Generic.HashSet<System.Int32>", false, true},
    // Native "press F" path. The manager button entry is the same one the game
    // uses for its interaction prompt; the registry lookup maps a world object
    // id to that entry so an egg can be picked up without synthesising input.
    {"Lens.Gameplay.Modules.Azur", "AzurWorld", "get_InteractMgr",
        "Azur.Gameplay.World.WorldInteract.WorldInteractManager", true, true},
    {"Azur.Gameplay.World.WorldInteract", "WorldInteractObject", "get_Host",
        "Azur.Gameplay.World.WorldInteract.WorldInteractHost", false, true},
    {"Azur.Gameplay.World.WorldInteract", "WorldInteractHost", "GetWorldEntity",
        "Lens.Gameplay.Modules.BigWorld.WorldEntity", false, true},
    {"Lens.Gameplay.Modules.BigWorld", "WorldEntity", "GetWorldGuid", "System.Int32", false, true},
    {"Azur.Gameplay.World.WorldInteract", "WorldInteractObject", "GetSID", "System.Int32", false,
        true},
    {"Azur.Gameplay.World.WorldInteract", "WorldInteractObject", "get_IsEnabled", "System.Boolean",
        false, true},
    {"Azur.Gameplay.World.WorldInteract", "WorldInteractObject", "get_CanTrigger", "System.Boolean",
        false, true},
    {"Azur.Gameplay.World.WorldInteract", "WorldInteractObject", "GetAction",
        "Azur.Gameplay.World.WorldInteract.WorldInteractActionBase", false, true},
    {"Azur.Gameplay.World.WorldInteract", "WorldInteractObject", "GetWorldPosition",
        "UnityEngine.Vector3", false, true},
    {"Azur.Gameplay.World.WorldInteract", "WorldInteractManager", "TryTriggerButtonClick",
        "System.Boolean", false, true, 1, {"System.Int32"}},
    // The raw action event is the fallback when the manager button refuses a
    // target that is already close: it keeps the animation/callback contract.
    {"Azur.Gameplay.World.WorldInteract", "WorldInteractObject", "TriggerInteractEvt", "System.Void",
        false, true, 1,
        {"Azur.Gameplay.World.WorldInteract.WorldInteractActionInvoker.InteractReason"}},
    {"System", "Enum", "Parse", "System.Object", true, true, 2,
        {"System.Type", "System.String"}},
    // Page manager: closes the egg acquisition page that appears after every
    // successful pick-up, so the next teleport is not suspended by it.
    {"Azur.Gameplay.UI", "UIManager", "IsPageShowed", "System.Boolean", true, true, 1,
        {"System.String"}},
    {"Azur.Gameplay.UI", "UIManager", "IsPageOpeningOrOpened", "System.Boolean", true, true, 1,
        {"System.String"}},
    {"Azur.Gameplay.UI", "UIManager", "Close", "System.Void", true, true, 4,
        {"System.String", "Azur.Gameplay.UI.UIOptions", "System.Action", "System.Boolean"}},
    {"Azur.Gameplay.UI", "UIManager", "GetPage", "Azur.Gameplay.UI.Page", true, true, 1,
        {"System.String"}},
    // ESC is the game's own dismissal path for the acquisition page. The page
    // stack entry is used so the page id string does not have to match.
    {"Azur.Gameplay.UI", "UIManager", "GetShowedTopPage", "Azur.Gameplay.UI.Page", true, true, 1,
        {"Azur.Gameplay.EUIGroup"}},
    {"Azur.Gameplay.UI", "UIManager", "TryTriggerSystemEsc", "System.Boolean", true, true, 1,
        {"Azur.Gameplay.UI.Page"}},
    // The acquisition display is a common UI cut-in, not a page. Its own close
    // entry and the manager's tag/name close are both bound here.
    {"Azur.Gameplay.UI", "UIManager", "CloseCutin", "System.Void", true, true, 1, {"System.Int32"}},
    {"Azur.Gameplay.UI", "UIManager", "CloseCutin", "System.Void", true, true, 1, {"System.String"}},
    {"UnityEngine", "Object", "FindObjectOfType", "UnityEngine.Object", true, true, 1,
        {"System.Type"}},
    {"UnityEngine", "Object", "FindObjectsOfType", "UnityEngine.Object[]", true, true, 1,
        {"System.Type"}},
    {"UnityEngine", "Resources", "FindObjectsOfTypeAll", "UnityEngine.Object[]", true, true, 1,
        {"System.Type"}},
};

struct Settings {
    int enabled{1};
    int labels{1};
    int showCollected{};
    // Candidate slots that the local map knows about but the game has not
    // spawned are hidden by default: only created eggs are real targets.
    int showNotSpawned{};
    float maxDistance{};
    int hideNearby{0};
    float nearbyDistance{30.0f};
    float iconScale{1.0f};
    std::array<float, 4> color{1.0f, 0.78f, 0.25f, 1.0f};
    bool operator==(const Settings&) const = default;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Settings, enabled, labels, showCollected, showNotSpawned,
                                              maxDistance, hideNearby, nearbyDistance,
                                   iconScale, color)
Json Schema() {
    return ObjectSchema({{"enabled", ToggleSchema()},
                         {"labels", ToggleSchema()},
                         {"showCollected", ToggleSchema()},
                         {"showNotSpawned", ToggleSchema()},
                         {"maxDistance", NumberSchema(0, 1500)},
                         {"hideNearby", ToggleSchema()},
                         {"nearbyDistance", NumberSchema(0, 100)},
                         {"iconScale", NumberSchema(0.5, 2)},
                         {"color", ArraySchema(4, NumberSchema(0, 1))}});
}
bool Valid(const Settings& s) {
    return Toggle(s.enabled) && Toggle(s.labels) && Toggle(s.showCollected) && Toggle(s.showNotSpawned) &&
           Range(s.maxDistance, 0, 1500) && Toggle(s.hideNearby) && Range(s.nearbyDistance, 0, 100) &&
           Range(s.iconScale, 0.5, 2) && InRange(s.color, 0, 1);
}

enum class State { Waiting, Scanning, Ready, Empty, Error, Unavailable };
// One automatic pass over the current world. The render-domain UI only
// publishes a command; every native call and this state live on the game thread.
enum class CollectPhase {
    Idle, Preparing, Teleporting, Approaching, Interacting, Closing, WaitingNew, Finished, Stopped, Failed
};

struct Marker {
    std::int32_t id{};
    double position[3]{};
    bool complete{};
    bool unknown{};
    bool dynamicSource{};
    bool active{};
    bool nest{};
    float distance{-1.0f};
    float screen[2]{};
    bool projected{};
    bool behind{};
    float dirX{};
    float dirY{};
    std::string name;
    std::string distanceText;
    std::string label;
};

struct Snapshot {
    std::uint32_t worldId{};
    std::uint32_t pixelWidth{};
    std::uint32_t pixelHeight{};
    bool cameraBasis{};
    State state{State::Waiting};
    std::vector<Marker> markers;
    std::uint32_t total{};
    std::uint32_t uncollected{};
    std::uint32_t projected{};
    float nearest{-1.0f};
};

class Root final {
   public:
    Root(const Context& runtime, Object* object)
        : api_(runtime.Functions()), handle_(object ? api_.il2cpp_gchandle_new(object, false) : nullptr) {}
    ~Root() {
        if (handle_) api_.il2cpp_gchandle_free(handle_);
    }
    Root(const Root&) = delete;
    Root& operator=(const Root&) = delete;
    Object* get() const { return handle_ ? api_.il2cpp_gchandle_get_target(handle_) : nullptr; }

   private:
    const CabbirdIl2CppApiV1& api_;
    CabbirdIl2CppGCHandleV1 handle_{};
};

template <class T>
bool Value(const Context& runtime, const Method* method, Object* object, void** arguments, T& output) {
    Object* result{};
    if (!method || !runtime.Invoke(method, object, arguments, &result) || !result) return false;
    const auto* storage = runtime.Functions().il2cpp_object_unbox(result);
    if (!storage) return false;
    std::memcpy(&output, storage, sizeof(T));
    return true;
}

bool InvokeObject(const Context& runtime, const Method* method, Object* object, void** arguments,
                  Object*& output) {
    output = nullptr;
    return method && runtime.Invoke(method, object, arguments, &output) && output != nullptr;
}

std::string ReadString(const Context& runtime, const Method* method, Object* object) {
    Object* result{};
    if (!method || !runtime.Invoke(method, object, nullptr, &result) || !result) return {};
    const auto text = runtime.ReadString(result, 96);
    return text ? *text : std::string{};
}

struct ContextData {
    explicit ContextData(const CabbirdHostApiV1* host) : text(host) {}

    cabbird::sdk::Localizer text;
    ConfigStore config;
    const CabbirdCoreServiceV1* core{};
    const CabbirdUiServiceV1* ui{};
    const CabbirdWindowServiceV1* windows{};
    const CabbirdIl2CppServiceV1* il2cpp{};
    const CabbirdUnityMetadataServiceV1* metadata{};
    const CabbirdUnityPlayerServiceV1* player{};
    // Optional write half: markers still work when teleport cannot be queried.
    const CabbirdUnityPlayerTeleportServiceV1* teleport{};
    const CabbirdUnityPlayerMotionServiceV1* motion{};
    const CabbirdUnityDumpServiceV1* dump{};
    bool dumpRequested{};
    const CabbirdUnityOverlayServiceV1* overlay{};
    const CabbirdGameLifecycleServiceV1* lifecycle{};

    CabbirdGenerationHandleV1 window{};
    CabbirdGenerationHandleV1 subscription{};
    CabbirdGenerationHandleV1 cleanup{};
    Settings settings;
    std::atomic<std::shared_ptr<const Settings>> display;
    std::atomic<std::shared_ptr<const Snapshot>> snapshot;
    std::atomic_bool rescan{};
    std::atomic<int> phase{static_cast<int>(State::Waiting)};

    std::array<const Method*, static_cast<std::size_t>(Call::Count)> methods_{};
    Field* mapField_{};
    Field* localField_{};
    Field* serverField_{};
    int completeState_{-1};
    int incompleteState_{-1};
    int noDataState_{-1};
    Field* dynamicPosField_{};
    Field* dynamicMapField_{};
    Field* dynamicWorldField_{};
    Field* dynamicSpawnerField_{};
    Field* interactField_{};
    std::atomic_bool pickupReady_{};
    bool loggedPickupBind_{};
    std::string pickupBindFailure_;
    std::atomic_bool popupReady_{};
    bool loggedPopupBind_{};
    std::string popupBindFailure_;
    std::chrono::steady_clock::time_point nextRewardWatch_{};
    std::chrono::steady_clock::time_point rewardSeenAt_{};
    std::string rewardProbeName_;
    std::uint32_t rewardCloseAttempts_{};
    std::vector<std::int32_t> uiGroups_;
    bool uiGroupsLoaded_{};
    std::int32_t cutinDiagTarget_{};
    std::int32_t pageProbeTarget_{};
    std::int32_t closedPageTarget_{};
    std::string closedPageName_;
    std::int32_t interactLogTarget_{};
    std::int32_t closeActionTarget_{};
    std::string closeActionPage_;
    std::uint32_t closeActionAttempts_{};
    bool pageNamesProbed_{};
    CabbirdGenerationHandleV1 holdHandle_{};
    double collectLandingY_{};
    std::chrono::steady_clock::time_point collectLandingAt_{};
    double collectEggPoint_[3]{};
    std::uint32_t collectFalls_{};
    std::uint32_t faceAttempts_{};
    std::uint32_t scanActive_{};
    std::uint32_t scanUnknown_{};
    bool idsFromClient_{};
    std::unordered_map<std::int32_t, bool> lastComplete_;
    std::uint32_t scanNativeActive_{};
    std::uint32_t scanDynamic_{};
    std::uint32_t scanComplete_{};
    std::uint32_t scanMissing_{};
    Field* cameraField_{};
    const Method* cameraGetTransform_{};
    const Method* transformGetPosition_{};
    const Method* transformGetForward_{};
    const Method* transformGetRight_{};
    Field* guideOuterField_{};
    Field* guideInnerField_{};
    FieldSetValue fieldSet_{};
    CabbirdIl2CppGCHandleV1 guideOwner_{};
    float guideOuterOriginal_{};
    float guideInnerOriginal_{};
    Field* hudZoomInField_{};
    Field* hudZoomOutField_{};
    CabbirdIl2CppGCHandleV1 hudOwner_{};
    float hudZoomInOriginal_{};
    float hudZoomOutOriginal_{};
    bool loggedGuide_{};
    bool loggedGuideFailure_{};
    bool nativeHudRegistered_{};
    std::vector<int> nativeHudIds_{};
    std::int32_t eggType_{};
    std::int32_t itemType_{};
    std::string nestName;
    bool bound_{};
    std::string bindFailure_;
    std::chrono::steady_clock::time_point retryBind_{};

    std::uint32_t worldId_{};
    std::vector<std::int32_t> ids_;
    std::size_t idIndex_{};
    std::vector<Marker> eggs_;
    std::unordered_map<std::int32_t, std::string> names_;
    std::unordered_set<std::int32_t> seen_;
    std::chrono::steady_clock::time_point nextScan_{};
    std::chrono::steady_clock::time_point nextPublish_{};
    std::chrono::steady_clock::time_point nextTick_{};
    State state_{State::Waiting};
    std::string lastFailure_;

    std::string fallbackName;
    std::string logBind;
    std::string logScan;
    std::string logSave;
    bool loggedBind_{};
    bool loggedScan_{};
    bool loggedSave_{};
    bool loggedBound_{};
    bool probed_{};
    std::uint32_t probeBudget_{0};
    bool loggedProjection_{};
    bool probedAll_{};
    const CabbirdTextureServiceV1* texture{};
    CabbirdGenerationHandleV1 textureHandle{};
    CabbirdGenerationHandleV1 nestTextureHandle{};
    CabbirdGenerationHandleV1 questionTextureHandle{};
    bool textureRequested_{};
    bool textureReady_{};
    bool nestTextureReady_{};
    bool loggedNestTexture_{};
    bool questionTextureReady_{};
    bool loggedQuestionTexture_{};
    bool loggedBadgeDraw_{};
    bool loggedTexture_{};
    bool loggedOverlay_{};
    bool canvasTried_{};
    bool canvasReady_{};
    CabbirdIl2CppGCHandleV1 canvasRoot_{};
    CabbirdIl2CppGCHandleV1 canvasTexture_{};
    CabbirdIl2CppGCHandleV1 canvasSprite_{};
    CabbirdIl2CppGCHandleV1 canvasIcon_{};
    std::chrono::steady_clock::time_point nextDrawDiag_{};
    std::uint32_t loggedWorld_{};
    std::size_t loggedEggs_{};
    bool loggedObjectCounts_{};
    bool probedHudApi_{};
    bool probedGuideApi_{};
    bool probedGuideShapes_{};
    bool loggedNestCount_{};
    std::unordered_map<std::int32_t, std::uint32_t> nestStateLog_;
    struct NestRuntimeState {
        bool collected{};
        std::time_t collectedAt{};
    };
    std::unordered_map<std::int32_t, NestRuntimeState> nestStates_;
    std::string lastNestStateJson_;
    bool nestStateDirty_{};
    int guideLogicWorldId_{};
    int guideIconMain_{};
    int guideShowAll_{};
    bool guideTested_{};
    std::chrono::steady_clock::time_point nextNativeHudAttempt_{};
    int nativeHudAttempts_{};

    // One automatic pass over the eggs of the current world. The render-domain
    // UI publishes a command and reads counters; the transaction itself runs on
    // the game thread.
    std::atomic<int> collectCommand_{0};  // -2 all, -1 stop, >0 single target id
    std::atomic<int> collectPhaseUi_{0};
    std::atomic<int> collectDoneUi_{0};
    std::atomic<std::int32_t> collectTargetUi_{0};
    std::atomic_bool collectActiveUi_{false};
    CollectPhase collectPhase_{CollectPhase::Idle};
    bool collectAll_{};
    std::int32_t collectPending_{};
    std::int32_t collectTarget_{};
    std::unordered_set<std::int32_t> collectDone_;
    double collectDesired_[3]{};
    double collectInteract_[3]{};
    std::int32_t collectSid_{};
    std::int32_t collectClickReason_{-1};
    bool collectInteractFound_{};
    bool collectInteractReady_{};
    std::uint64_t collectEntity_{};
    std::uint32_t collectSequence_{};
    std::uint32_t collectRetries_{};
    std::uint32_t collectApproach_{};
    std::uint32_t collectTriggers_{};
    std::uint32_t collectCompleted_{};
    std::uint32_t collectSkipped_{};
    std::uint32_t collectConsecutiveFailures_{};
    std::chrono::steady_clock::time_point collectDeadline_{};
    std::chrono::steady_clock::time_point collectNext_{};
    std::chrono::steady_clock::time_point collectIdleSince_{};
    std::chrono::steady_clock::time_point collectClosingAt_{};
    std::string collectAction_;

};

const Method* MethodAt(const ContextData& c, Call call) {
    return c.methods_[static_cast<std::size_t>(call)];
}

void SetPhase(ContextData& c, State state) {
    c.state_ = state;
    c.phase.store(static_cast<int>(state));
}

void LogMessage(ContextData& c, bool& once, const std::string& message) {
    if (once || !c.core || !c.core->log) return;
    once = true;
    c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING, StringView(message));
}

bool BindMapField(ContextData& c, const Context& runtime) {
    if (c.metadata) {
        CabbirdUnityFieldRequestV1 request{sizeof(request), sizeof(void*), StringView(kSceneType),
                                           StringView("map"), StringView(kMapType)};
        CabbirdUnityFieldResultV1 result{sizeof(result)};
        static_cast<void>(c.metadata->resolve_instance_field(c.metadata->user, &request, &result));
    }
    auto* type = runtime.FindClassAnyImage("Azur.Gameplay.World.Service", "SceneService");
    c.mapField_ = type ? runtime.FindField(type, "map") : nullptr;
    const auto& api = runtime.Functions();
    return c.mapField_ && runtime.TypeName(api.il2cpp_field_get_type(c.mapField_)) == kMapType;
}

// LocalMap holds the objects the client has registered for the current world.
// Its list is the authoritative egg enumeration; MapService also answers the
// same call for the whole world table, which includes not-yet-spawned slots.
bool BindLocalMapField(ContextData& c, const Context& runtime) {
    auto* type = runtime.FindClassAnyImage("Azur.Gameplay.World.Service.Map", "MapService");
    c.localField_ = type ? runtime.FindField(type, "m_Local") : nullptr;
    if (!c.localField_) return false;
    const auto& api = runtime.Functions();
    if ((api.il2cpp_field_get_flags(c.localField_) & 0x10u) != 0 ||
        runtime.TypeName(api.il2cpp_field_get_type(c.localField_)) !=
            "Azur.Gameplay.World.Service.Map.LocalMap") {
        c.localField_ = nullptr;
        return false;
    }
    return true;
}

// ServerMap keeps the authoritative completion state. MapService's own
// IsObjectComplete folds TDWorldmap.InitialComplete into "complete", which is a
// table default rather than a confirmed collection and would hide real eggs.
bool BindServerMap(ContextData& c, const Context& runtime) {
    const auto& api = runtime.Functions();
    auto* mapType = runtime.FindClassAnyImage("Azur.Gameplay.World.Service.Map", "MapService");
    c.serverField_ = mapType ? runtime.FindField(mapType, "m_Server") : nullptr;
    if (c.serverField_ &&
        ((api.il2cpp_field_get_flags(c.serverField_) & 0x10u) != 0 ||
         runtime.TypeName(api.il2cpp_field_get_type(c.serverField_)) !=
             "Azur.Gameplay.World.Service.Map.ServerMap"))
        c.serverField_ = nullptr;
    auto* states = runtime.FindClassAnyImage("Azur.Gameplay.World.Service.Map",
                                             "EObjectServerCompleteState");
    if (!states) return c.serverField_ != nullptr;
    const auto literal = [&](const char* name, int& output) {
        auto* field = runtime.FindField(states, name);
        if (!field || (api.il2cpp_field_get_flags(field) & 0x40u) == 0) return;
        api.il2cpp_field_static_get_value(field, &output);
    };
    literal("Complete", c.completeState_);
    literal("UnComplete", c.incompleteState_);
    literal("NoData", c.noDataState_);
    return c.serverField_ != nullptr && c.completeState_ >= 0;
}

bool BindDynamicData(ContextData& c, const Context& runtime) {
    auto* type = runtime.FindClassAnyImage("Azur.Gameplay.Table", "WorldMapObjCfgData");
    if (!type) return false;
    const auto& api = runtime.Functions();
    const auto field = [&](const char* name, const char* expected) -> Field* {
        auto* found = runtime.FindField(type, name);
        if (!found || (api.il2cpp_field_get_flags(found) & 0x10u) != 0) return nullptr;
        return runtime.TypeName(api.il2cpp_field_get_type(found)) == expected ? found : nullptr;
    };
    c.dynamicPosField_ = field("pos", "UnityEngine.Vector3");
    c.dynamicMapField_ = field("mapId", "System.Int32");
    c.dynamicWorldField_ = field("worldMapId", "System.Int32");
    c.dynamicSpawnerField_ = field("spawnerId", "System.Int32");
    if (!c.dynamicPosField_ || !c.dynamicMapField_ || !c.dynamicWorldField_ ||
        !c.dynamicSpawnerField_) {
        c.dynamicPosField_ = c.dynamicMapField_ = c.dynamicWorldField_ = c.dynamicSpawnerField_ =
            nullptr;
        return false;
    }
    return true;
}

bool BindCameraField(ContextData& c, const Context& runtime) {
    auto* type = runtime.FindClassAnyImage("Lens.Framework.Managers", "CameraManager");
    c.cameraField_ = type ? runtime.FindField(type, "<mainCamera>k__BackingField") : nullptr;
    auto* cameraClass = runtime.FindClassAnyImage("UnityEngine", "Camera");
    c.cameraGetTransform_ = cameraClass
        ? runtime.FindMethodBySignature(cameraClass, "get_transform", {}) : nullptr;
    auto* transformClass = runtime.FindClassAnyImage("UnityEngine", "Transform");
    c.transformGetPosition_ = transformClass
        ? runtime.FindMethodBySignature(transformClass, "get_position", {}) : nullptr;
    c.transformGetForward_ = transformClass
        ? runtime.FindMethodBySignature(transformClass, "get_forward", {}) : nullptr;
    c.transformGetRight_ = transformClass
        ? runtime.FindMethodBySignature(transformClass, "get_right", {}) : nullptr;
    if (!c.cameraField_) return false;
    const auto& api = runtime.Functions();
    if ((api.il2cpp_field_get_flags(c.cameraField_) & 0x10u) == 0 ||
        runtime.TypeName(api.il2cpp_field_get_type(c.cameraField_)) != "UnityEngine.Camera") {
        c.cameraField_ = nullptr;
        return false;
    }
    return true;
}

bool BindNativeGuide(ContextData& c, const Context& runtime) {
    auto fail = [&](const char* reason) {
        if (c.core && c.core->log)
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING,
                        StringView(std::string("Kibo Egg Markers: native guide bind: ") + reason));
        return false;
    };
    auto* hudType = runtime.FindClassAnyImage("Lens.Gameplay.Modules.Azur.WorldHud", "WorldHudManager");
    if (!hudType) return fail("WorldHudManager class missing");
    c.hudZoomInField_ = runtime.FindField(hudType, "zoomInDis");
    c.hudZoomOutField_ = runtime.FindField(hudType, "zoomOutDis");
    if (!c.hudZoomInField_ || !c.hudZoomOutField_)
        return fail("WorldHudManager zoom fields missing");
    const auto& api = runtime.Functions();
    if (runtime.TypeName(api.il2cpp_field_get_type(c.hudZoomInField_)) != "System.Single" ||
        runtime.TypeName(api.il2cpp_field_get_type(c.hudZoomOutField_)) != "System.Single")
        return fail("WorldHudManager zoom field types are not Single");
    HMODULE module = GetModuleHandleW(L"GameAssembly.dll");
    c.fieldSet_ = module ? reinterpret_cast<FieldSetValue>(
                               GetProcAddress(module, "il2cpp_field_set_value"))
                         : nullptr;
    if (!c.fieldSet_) return fail("il2cpp_field_set_value export missing");
    if (!MethodAt(c, Call::HudManager))
        return fail("AzurWorld.get_HUDMgr missing");
    return true;
}

void RestoreNativeGuide(ContextData& c, const Context& runtime) {
    if (!c.guideOwner_) return;
    const auto& api = runtime.Functions();
    auto* manager = api.il2cpp_gchandle_get_target(c.guideOwner_);
    if (manager && c.fieldSet_) {
        c.fieldSet_(manager, c.guideOuterField_, &c.guideOuterOriginal_);
        c.fieldSet_(manager, c.guideInnerField_, &c.guideInnerOriginal_);
        if (auto* update = MethodAt(c, Call::GuideUpdate)) {
            Object* ignored{};
            static_cast<void>(runtime.Invoke(update, manager, nullptr, &ignored));
        }
    }
    api.il2cpp_gchandle_free(c.guideOwner_);
    c.guideOwner_ = {};
}

void ApplyNativeGuide(ContextData& c, const Context& runtime) {
    if (!c.guideOuterField_ || !c.guideInnerField_) return;
    auto fail = [&](const char* reason) {
        if (!c.loggedGuideFailure_ && c.core && c.core->log) {
            c.loggedGuideFailure_ = true;
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING,
                        StringView(std::string("Kibo Egg Markers: native guide apply: ") + reason));
        }
    };
    auto* getter = MethodAt(c, Call::GuideManager);
    if (!getter || !c.fieldSet_) { fail("getter or field setter unavailable"); return; }
    Object* manager{};
    if (!InvokeObject(runtime, getter, nullptr, nullptr, manager) || !manager) {
        fail("ScreenGuideManager not ready");
        return;
    }
    const auto& api = runtime.Functions();
    if (c.guideOwner_ && api.il2cpp_gchandle_get_target(c.guideOwner_) == manager) return;
    RestoreNativeGuide(c, runtime);
    Root root(runtime, manager);
    float outer{}, inner{};
    api.il2cpp_field_get_value(manager, c.guideOuterField_, &outer);
    api.il2cpp_field_get_value(manager, c.guideInnerField_, &inner);
    c.guideOwner_ = api.il2cpp_gchandle_new(manager, false);
    if (!c.guideOwner_) return;
    c.guideOuterOriginal_ = outer;
    c.guideInnerOriginal_ = inner;
    float outerValue = std::numeric_limits<float>::max();
    float innerValue = -1.0f;
    c.fieldSet_(manager, c.guideOuterField_, &outerValue);
    c.fieldSet_(manager, c.guideInnerField_, &innerValue);
    if (auto* update = MethodAt(c, Call::GuideUpdate)) {
        Object* ignored{};
        static_cast<void>(runtime.Invoke(update, manager, nullptr, &ignored));
    }
    if (!c.loggedGuide_ && c.core && c.core->log) {
        c.loggedGuide_ = true;
        c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO,
                    StringView("Kibo Egg Markers: native screen-guide range expanded"));
    }
}

void ApplyWorldHudRange(ContextData& c, const Context& runtime) {
    if (!c.fieldSet_ || !c.hudZoomInField_ || !c.hudZoomOutField_) return;
    auto* getter = MethodAt(c, Call::HudManager);
    if (!getter) return;
    Object* manager{};
    if (!InvokeObject(runtime, getter, nullptr, nullptr, manager) || !manager) return;
    const auto& api = runtime.Functions();
    if (c.hudOwner_ && api.il2cpp_gchandle_get_target(c.hudOwner_) == manager) {
        float huge = std::numeric_limits<float>::max();
        c.fieldSet_(manager, c.hudZoomInField_, &huge);
        c.fieldSet_(manager, c.hudZoomOutField_, &huge);
        return;
    }
    if (c.hudOwner_) {
        auto* old = api.il2cpp_gchandle_get_target(c.hudOwner_);
        if (old) {
            c.fieldSet_(old, c.hudZoomInField_, &c.hudZoomInOriginal_);
            c.fieldSet_(old, c.hudZoomOutField_, &c.hudZoomOutOriginal_);
        }
        api.il2cpp_gchandle_free(c.hudOwner_);
        c.hudOwner_ = {};
    }
    float in{}, out{};
    api.il2cpp_field_get_value(manager, c.hudZoomInField_, &in);
    api.il2cpp_field_get_value(manager, c.hudZoomOutField_, &out);
    c.hudOwner_ = api.il2cpp_gchandle_new(manager, false);
    if (!c.hudOwner_) return;
    c.hudZoomInOriginal_ = in;
    c.hudZoomOutOriginal_ = out;
    float huge = std::numeric_limits<float>::max();
    c.fieldSet_(manager, c.hudZoomInField_, &huge);
    c.fieldSet_(manager, c.hudZoomOutField_, &huge);
    if (c.core && c.core->log)
        c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO,
                    StringView("Kibo Egg Markers: native world HUD zoom range expanded " +
                               std::to_string(in) + " / " + std::to_string(out)));
}

void RestoreWorldHudRange(ContextData& c, const Context& runtime) {
    if (!c.hudOwner_) return;
    const auto& api = runtime.Functions();
    auto* manager = api.il2cpp_gchandle_get_target(c.hudOwner_);
    if (manager && c.fieldSet_) {
        c.fieldSet_(manager, c.hudZoomInField_, &c.hudZoomInOriginal_);
        c.fieldSet_(manager, c.hudZoomOutField_, &c.hudZoomOutOriginal_);
    }
    api.il2cpp_gchandle_free(c.hudOwner_);
    c.hudOwner_ = {};
}

bool BindItemType(ContextData& c, const Context& runtime) {
    const auto& api = runtime.Functions();
    auto* type = runtime.FindClassAnyImage("Lens.Gameplay.Modules.Azur", "EWorldObjectType");
    auto* field = type ? runtime.FindField(type, "Item") : nullptr;
    if (!field || runtime.TypeName(api.il2cpp_field_get_type(field)) != kObjectType ||
        (api.il2cpp_field_get_flags(field) & 0x40u) == 0)
        return false;
    api.il2cpp_field_static_get_value(field, &c.itemType_);
    return c.itemType_ != 0;
}

bool BindGuideEnums(ContextData& c, const Context& runtime) {
    const auto& api = runtime.Functions();
    const auto literal = [&](CabbirdIl2CppClassV1* type, const char* name, int& output) {
        auto* field = type ? runtime.FindField(type, name) : nullptr;
        if (!field || (api.il2cpp_field_get_flags(field) & 0x40u) == 0) return false;
        api.il2cpp_field_static_get_value(field, &output);
        return true;
    };
    auto* logic = runtime.FindClassAnyImage("Lens.Gameplay.Modules.ScreenGuide", "EScreenGuideLogicType");
    auto* icons = runtime.FindClassAnyImage("Lens.Gameplay.Modules.ScreenGuide", "EGuideIconType");
    auto* flags = runtime.FindClassAnyImage("Lens.Gameplay.Modules.ScreenGuide", "EScreenGuideShowFlag");
    return literal(logic, "WorldIDTarget", c.guideLogicWorldId_) &&
           literal(icons, "Normal_Main", c.guideIconMain_) &&
           literal(flags, "All", c.guideShowAll_);
}

bool BindEggType(ContextData& c, const Context& runtime) {
    const auto& api = runtime.Functions();
    auto* type = runtime.FindClassAnyImage("Lens.Gameplay.Modules.Azur", "EWorldObjectType");
    auto* field = type ? runtime.FindField(type, "KiboEgg") : nullptr;
    if (!field || runtime.TypeName(api.il2cpp_field_get_type(field)) != kObjectType ||
        (api.il2cpp_field_get_flags(field) & 0x40u) == 0)
        return false;
    api.il2cpp_field_static_get_value(field, &c.eggType_);
    return true;
}

// The pick-up path binds separately from the marker matrix: a missing native
// interaction entry must not take the markers down with it.
bool BindInteractField(ContextData& c, const Context& runtime) {
    auto* manager = runtime.FindClassAnyImage("Azur.Gameplay.World.WorldInteract",
                                              "WorldInteractManager");
    c.interactField_ = manager ? runtime.FindField(manager, "m_AllWorldInteracts") : nullptr;
    if (!c.interactField_) return false;
    const auto& api = runtime.Functions();
    if ((api.il2cpp_field_get_flags(c.interactField_) & 0x10u) != 0 ||
        runtime.TypeName(api.il2cpp_field_get_type(c.interactField_)) !=
            "System.Collections.Generic.Dictionary<System.Int32,Azur.Gameplay.World.WorldInteract.WorldInteractObject>") {
        c.interactField_ = nullptr;
        return false;
    }
    return true;
}

bool BindPickup(ContextData& c, const Context& runtime) {
    c.pickupReady_.store(false);
    c.pickupBindFailure_.clear();
    const auto require = [&](Call call, const char* name) {
        if (MethodAt(c, call)) return true;
        c.pickupBindFailure_ = std::string(name) + " runtime shape unavailable";
        return false;
    };
    if (!require(Call::InteractManager, "AzurWorld.get_InteractMgr") ||
        !require(Call::InteractHost, "WorldInteractObject.get_Host") ||
        !require(Call::InteractEntity, "WorldInteractHost.GetWorldEntity") ||
        !require(Call::InteractGuid, "WorldEntity.GetWorldGuid") ||
        !require(Call::InteractSid, "WorldInteractObject.GetSID") ||
        !require(Call::InteractEnabled, "WorldInteractObject.get_IsEnabled") ||
        !require(Call::InteractAction, "WorldInteractObject.GetAction") ||
        !require(Call::InteractPosition, "WorldInteractObject.GetWorldPosition") ||
        !require(Call::InteractTrigger, "WorldInteractManager.TryTriggerButtonClick") ||
        !require(Call::Active, "MapService.IsObjectActive")) {
        // The first missing entry already named the failure.
    } else if (!c.teleport) {
        c.pickupBindFailure_ = "player-teleport service unavailable";
    } else if (!BindInteractField(c, runtime)) {
        c.pickupBindFailure_ = "WorldInteractManager.m_AllWorldInteracts unavailable";
    }
    if (!c.pickupBindFailure_.empty()) {
        if (!c.loggedPickupBind_ && c.core && c.core->log) {
            c.loggedPickupBind_ = true;
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING,
                        StringView("Kibo Egg Markers: pick-up unavailable: " + c.pickupBindFailure_));
        }
        return false;
    }
    c.pickupReady_.store(true);
    return true;
}

bool BindPopup(ContextData& c, const Context& runtime) {
    c.popupReady_.store(false);
    c.popupBindFailure_.clear();
    const auto require = [&](Call call, const char* name) {
        if (MethodAt(c, call)) return true;
        c.popupBindFailure_ = std::string(name) + " runtime shape unavailable";
        return false;
    };
    if (!require(Call::PageShowed, "UIManager.IsPageShowed") ||
        !require(Call::PageClose, "UIManager.Close") ||
        !require(Call::PageTop, "UIManager.GetShowedTopPage") ||
        !require(Call::PageSystemEsc, "UIManager.TryTriggerSystemEsc") ||
        !require(Call::CutinCloseTag, "UIManager.CloseCutin(int)") ||
        !require(Call::CutinCloseName, "UIManager.CloseCutin(string)") ||
        !require(Call::FindCutin, "Object.FindObjectOfType(Type)")) {
        if (!c.loggedPopupBind_ && c.core && c.core->log) {
            c.loggedPopupBind_ = true;
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING,
                        StringView("Kibo Egg Markers: reward page close unavailable: " +
                                   c.popupBindFailure_));
        }
        return false;
    }
    c.popupReady_.store(true);
    return true;
}

const Method* FindShapeMethod(const Context& runtime, CabbirdIl2CppClassV1* type, const Shape& shape) {
    switch (shape.parameterCount) {
        case 0: return runtime.FindMethodBySignature(type, shape.method, {});
        case 1: return runtime.FindMethodBySignature(type, shape.method, {shape.parameters[0]});
        case 2:
            return runtime.FindMethodBySignature(type, shape.method,
                                                 {shape.parameters[0], shape.parameters[1]});
        case 3:
            return runtime.FindMethodBySignature(
                type, shape.method, {shape.parameters[0], shape.parameters[1], shape.parameters[2]});
        case 4:
            return runtime.FindMethodBySignature(
                type, shape.method,
                {shape.parameters[0], shape.parameters[1], shape.parameters[2], shape.parameters[3]});
        case 5:
            return runtime.FindMethodBySignature(
                type, shape.method, {shape.parameters[0], shape.parameters[1], shape.parameters[2],
                                     shape.parameters[3], shape.parameters[4]});
        case 6:
            return runtime.FindMethodBySignature(
                type, shape.method, {shape.parameters[0], shape.parameters[1], shape.parameters[2],
                                     shape.parameters[3], shape.parameters[4], shape.parameters[5]});
        case 7:
            return runtime.FindMethodBySignature(
                type, shape.method, {shape.parameters[0], shape.parameters[1], shape.parameters[2],
                                     shape.parameters[3], shape.parameters[4], shape.parameters[5],
                                     shape.parameters[6]});
        default: return nullptr;
    }
}

bool ContainsAnyI(const std::string& value, std::initializer_list<const char*> needles) {
    std::string lower(value);
    for (char& ch : lower) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    for (const auto* needle : needles) {
        std::string wanted(needle);
        for (char& ch : wanted) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        if (lower.find(wanted) != std::string::npos) return true;
    }
    return false;
}
void ProbeLog(ContextData& c, const std::string& message) {
    if (c.probeBudget_ == 0 || !c.core || !c.core->log) return;
    --c.probeBudget_;
    c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO, StringView("PROBE: " + message));
}
void ProbeClass(ContextData& c, const Context& runtime, const char* namespaze, const char* klass,
                bool allMethods = false) {
    const auto& api = runtime.Functions();
    auto* type = runtime.FindClassAnyImage(namespaze, klass);
    if (!type) return;
    auto* parent = api.il2cpp_class_get_parent(type);
    ProbeLog(c, std::string("class ") + namespaze + "." + klass +
                " parent=" + (parent ? runtime.TypeName(api.il2cpp_class_get_type(parent)) : std::string("none")));
    void* iterator{};
    while (auto* method = api.il2cpp_class_get_methods(type, &iterator)) {
        const char* name = api.il2cpp_method_get_name(method);
        if (!name) continue;
        const auto result = runtime.TypeName(api.il2cpp_method_get_return_type(method));
        if (!allMethods &&
            !ContainsAnyI(name, {"hud", "guide", "mark", "collect", "egg", "tip", "distance", "refresh", "update"}))
            continue;
        ProbeLog(c, std::string("  method ") + name + " -> " + result +
                    " params=" + std::to_string(api.il2cpp_method_get_param_count(method)));
    }
    HMODULE game = GetModuleHandleW(L"GameAssembly.dll");
    auto classFields = game ? reinterpret_cast<ClassGetFields>(GetProcAddress(game, "il2cpp_class_get_fields"))
                            : nullptr;
    auto fieldName = game ? reinterpret_cast<FieldGetName>(GetProcAddress(game, "il2cpp_field_get_name"))
                          : nullptr;
    auto fieldOffset = game ? reinterpret_cast<FieldGetOffset>(GetProcAddress(game, "il2cpp_field_get_offset"))
                            : nullptr;
    if (classFields && fieldName) {
        void* fieldIterator{};
        while (auto* field = classFields(type, &fieldIterator)) {
            const char* name = fieldName(field);
            if (!name) continue;
            const auto fieldType = runtime.TypeName(api.il2cpp_field_get_type(field));
            ProbeLog(c, std::string("  FIELD ") + name + " : " + fieldType +
                        " offset=" + std::to_string(fieldOffset ? fieldOffset(field) : 0) +
                        " static=" + std::to_string((api.il2cpp_field_get_flags(field) & 0x10u) != 0));
        }
    }
    for (const auto* fieldName : {"m_MainScreenOuterDistanceSqr", "m_MainScreenHudDistanceSqr",
             "m_OuterDistanceSqr", "m_InnerDistanceSqr", "m_DistanceSqr", "m_ShowDistanceSqr",
             "m_GuideDistanceSqr", "m_CollectDistanceSqr", "m_CollectibleDistanceSqr",
             "m_MainScreenDistanceSqr", "m_HudDistanceSqr", "m_TipDistanceSqr", "m_GuideRange",
             "m_MaxDistance", "m_MinDistance", "m_ShowDistance", "m_HideDistance", "m_Distance",
             "m_Radius", "m_MainScreenOuterDistance", "m_MainScreenHudDistance", "m_OuterDistance",
             "m_InnerDistance", "m_ShowDistanceSquared", "m_HudDistanceSquared", "m_MaxShowDistance",
             "m_MinShowDistance", "m_GuideDistance", "m_GuideRangeSqr", "m_VisibleDistance",
             "m_ShowRange", "m_HudRange", "distance", "range", "showDistance", "m_MaxDistance2",
             "m_TriggerDistance", "m_ActiveDistance", "m_OutRange", "m_InnerRange",
             "m_ShowDistance2", "m_GuideRange", "m_VisibleRange"}) {
        auto* field = runtime.FindField(type, fieldName);
        if (!field) continue;
        ProbeLog(c, std::string("  field ") + fieldName + " : " +
                    runtime.TypeName(api.il2cpp_field_get_type(field)) +
                    " static=" + std::to_string((api.il2cpp_field_get_flags(field) & 0x10u) != 0));
    }
}
void Probe(ContextData& c, const Context& runtime) {
    const auto& api = runtime.Functions();
    auto* world = runtime.FindClassAnyImage("Lens.Gameplay.Modules.Azur", "AzurWorld");
    if (!world) {
        ProbeLog(c, "AzurWorld class missing");
        return;
    }
    void* iterator{};
    while (auto* method = api.il2cpp_class_get_methods(world, &iterator)) {
        const char* name = api.il2cpp_method_get_name(method);
        if (!name) continue;
        std::string text(name);
        const auto result = runtime.TypeName(api.il2cpp_method_get_return_type(method));
        if (!ContainsAnyI(text, {"hud", "guide", "mark", "collect", "egg", "tip"}) &&
            !ContainsAnyI(result, {"hud", "guide", "mark", "collect"}))
            continue;
        ProbeLog(c, std::string("AzurWorld.") + text + " -> " + result);
    }
    ProbeClass(c, runtime, "Azur.Gameplay.WorldScreenHud", "WorldScreenHudManager", true);
    ProbeClass(c, runtime, "Lens.Gameplay.Modules.ScreenGuide", "ScreenGuideManager", true);
    ProbeClass(c, runtime, "Lens.Gameplay.Modules.Azur.HUD2", "WorldInteractHUDManager", true);
    ProbeClass(c, runtime, "Lens.Gameplay.Managers", "GuideManager", true);
    ProbeClass(c, runtime, "Lens.Gameplay.Modules.Azur.WorldHud", "SpecialMonsterHudManager", true);
    ProbeClass(c, runtime, "Lens.Gameplay.Modules.ScreenGuide", "ScreenGuideBaseItem", true);
    ProbeClass(c, runtime, "Lens.Gameplay.Modules.ScreenGuide", "ScreenGuideItem", true);
    ProbeClass(c, runtime, "Lens.Gameplay.Modules.ScreenGuide", "ScreenGuideConfig", true);
    ProbeClass(c, runtime, "Lens.Gameplay.Modules.ScreenGuide", "ScreenGuideCondition", true);
    ProbeClass(c, runtime, "Azur.Gameplay.Table", "TDWorldHud", true);
    ProbeClass(c, runtime, "Azur.Gameplay.Table", "TDWorldHudType", true);
    ProbeClass(c, runtime, "Azur.Gameplay.WorldScreenHud", "WorldScreenHudEntity", true);
    ProbeClass(c, runtime, "Lens.Gameplay.Modules.Azur.HUD2", "HUDDispatcher", true);
    ProbeClass(c, runtime, "Lens.Gameplay.UI", "MapNodeBase", true);
    ProbeClass(c, runtime, "Lens.Gameplay.UI", "MapStore", true);
    ProbeClass(c, runtime, "Lens.Gameplay.UI", "NodeTargetInfo", true);
    ProbeClass(c, runtime, "Lens.Gameplay.Modules.Azur.WorldHud", "HudEntityBase", false);
    ProbeClass(c, runtime, "Lens.Gameplay.Modules.Azur.WorldHud", "HudEntity", false);
    ProbeClass(c, runtime, "Lens.Gameplay.Modules.Azur.WorldHud", "HudDataHandler", true);
    ProbeClass(c, runtime, "Lens.Gameplay.Modules.Azur.WorldHud", "HudViewHandler", true);
    ProbeClass(c, runtime, "Lens.Gameplay.Modules.Azur.WorldHud", "AttachInfo", true);
    ProbeClass(c, runtime, "Azur.Gameplay.WorldScreenHud", "WorldScreenHudEntity", false);
    ProbeClass(c, runtime, "Lens.Gameplay.UI", "MapPointItem", false);
    for (const char* klass : {"WorldHudManager", "HudManager", "BaseHudManager", "SpecialItemHudManager",
             "CollectHudManager", "CollectibleHudManager", "CollectionHudManager", "CollectingHudManager",
             "WorldCollectHudManager", "WorldCollectingHudManager", "WorldItemHudManager", "ItemHudManager",
             "GuideHudManager", "ScreenGuideManager", "ModuleScreenGuide", "ScreenGuide",
             "MapMarkHudManager", "MapMarkerHudManager", "MarkerHudManager", "WorldMarkHudManager",
             "WorldObjectHudManager", "ObjectHudManager", "InteractHudManager", "EggHudManager",
             "KiboEggHudManager", "PetEggHudManager", "HudContext", "WorldHudContext"})
        ProbeClass(c, runtime, "Lens.Gameplay.Modules.Azur.WorldHud", klass);
}

void ProbeHudEnum(ContextData& c, const Context& runtime) {
    const auto& api = runtime.Functions();
    auto log = [&](const std::string& text) {
        if (c.core && c.core->log)
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO, StringView("PROBE_HUD " + text));
    };
    HMODULE game = GetModuleHandleW(L"GameAssembly.dll");
    auto classFields = game ? reinterpret_cast<ClassGetFields>(GetProcAddress(game, "il2cpp_class_get_fields")) : nullptr;
    auto fieldName = game ? reinterpret_cast<FieldGetName>(GetProcAddress(game, "il2cpp_field_get_name")) : nullptr;
    if (!classFields || !fieldName) { log("field enumeration unavailable"); return; }
    auto classFromType = game ? reinterpret_cast<ClassFromType>(GetProcAddress(game, "il2cpp_class_from_type"))
                              : nullptr;
    auto* hudEntity = runtime.FindClassAnyImage("Lens.Gameplay.Modules.Azur.WorldHud", "HudEntityBase");
    auto* hudTypeField = hudEntity ? runtime.FindField(hudEntity, "<HudType>k__BackingField") : nullptr;
    if (classFromType && hudTypeField) {
        auto* enumClass = classFromType(api.il2cpp_field_get_type(hudTypeField));
        if (enumClass) {
            log("class HudType enum");
            void* enumIterator{};
            while (auto* field = classFields(enumClass, &enumIterator)) {
                const char* name = fieldName(field);
                if (!name || (api.il2cpp_field_get_flags(field) & 0x40u) == 0) continue;
                std::int32_t value{};
                api.il2cpp_field_static_get_value(field, &value);
                log(std::string("value ") + name + " = " + std::to_string(value));
            }
        }
    }
    const struct { const char* ns; const char* name; } candidates[] = {
        {"Lens.Gameplay.Modules.Azur.WorldHud", "EWorldHudType"},
        {"Lens.Gameplay.Modules.Azur.WorldHud.WorldHudDefine", "EWorldHudType"},
        {"Lens.Gameplay.Modules.Azur.WorldHud", "WorldHudDefine+EWorldHudType"},
        {"Lens.Gameplay.Modules.Azur.WorldHud.WorldHudDefine", "EWorldHudType"}
    };
    for (const auto& candidate : candidates) {
        auto* type = runtime.FindClassAnyImage(candidate.ns, candidate.name);
        if (!type) continue;
        log(std::string("class ") + candidate.ns + "." + candidate.name);
        void* iterator{};
        while (auto* field = classFields(type, &iterator)) {
            const char* name = fieldName(field);
            if (!name) continue;
            if ((api.il2cpp_field_get_flags(field) & 0x40u) == 0) continue;
            std::int32_t value{};
            api.il2cpp_field_static_get_value(field, &value);
            log(std::string("value ") + name + " = " + std::to_string(value));
        }
    }
}

void ProbeGuideApi(ContextData& c, const Context& runtime) {
    const auto& api = runtime.Functions();
    auto log = [&](const std::string& text) {
        if (c.core && c.core->log)
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO, StringView("PROBE_GUIDE " + text));
    };
    auto* manager = runtime.FindClassAnyImage("Lens.Gameplay.Modules.ScreenGuide", "ScreenGuideManager");
    if (!manager) { log("ScreenGuideManager missing"); return; }
    void* iterator{};
    while (auto* method = api.il2cpp_class_get_methods(manager, &iterator)) {
        const char* name = api.il2cpp_method_get_name(method);
        if (!name) continue;
        std::string methodName(name);
        if (methodName.find("AddGuideItem") == std::string::npos &&
            methodName.find("GetGuideItems") == std::string::npos) continue;
        std::string text = methodName + " -> " + runtime.TypeName(api.il2cpp_method_get_return_type(method)) + " params=";
        const auto count = api.il2cpp_method_get_param_count(method);
        for (std::uint32_t index = 0; index < count; ++index) {
            if (index) text += ", ";
            text += runtime.TypeName(api.il2cpp_method_get_param(method, index));
        }
        log(text);
    }
    ProbeHudEnum(c, runtime);
    for (const char* namespaceName : {"Lens.Gameplay.Modules.Azur.WorldHud", "Azur.Gameplay.WorldScreenHud"}) {
        for (const char* className : {"WorldHudManager", "WorldScreenHudManager"}) {
            auto* type = runtime.FindClassAnyImage(namespaceName, className);
            if (!type) continue;
            void* methodIterator{};
            while (auto* method = api.il2cpp_class_get_methods(type, &methodIterator)) {
                const char* name = api.il2cpp_method_get_name(method);
                if (!name || (std::string(name).find("RegisterHud") == std::string::npos &&
                              std::string(name).find("UnregisterHud") == std::string::npos)) continue;
                std::string text = std::string(namespaceName) + "." + className + "." + name + " params=";
                const auto count = api.il2cpp_method_get_param_count(method);
                for (std::uint32_t index = 0; index < count; ++index) {
                    if (index) text += ", ";
                    text += runtime.TypeName(api.il2cpp_method_get_param(method, index));
                }
                log(text);
            }
        }
    }
    auto* icons = runtime.FindClassAnyImage("Lens.Gameplay.Modules.ScreenGuide", "EGuideIconType");
    HMODULE game = GetModuleHandleW(L"GameAssembly.dll");
    auto classFields = game ? reinterpret_cast<ClassGetFields>(GetProcAddress(game, "il2cpp_class_get_fields")) : nullptr;
    auto fieldName = game ? reinterpret_cast<FieldGetName>(GetProcAddress(game, "il2cpp_field_get_name")) : nullptr;
    if (!icons || !classFields || !fieldName) { log("EGuideIconType enumeration unavailable"); return; }
    void* fieldIterator{};
    while (auto* field = classFields(icons, &fieldIterator)) {
        const char* name = fieldName(field);
        if (!name) continue;
        if ((api.il2cpp_field_get_flags(field) & 0x40u) == 0) continue;
        std::int32_t value{};
        api.il2cpp_field_static_get_value(field, &value);
        log(std::string("icon ") + name + " = " + std::to_string(value));
    }
}

const Method* MemberMethod(const Context& runtime, Object* object, const char* name,
                         std::initializer_list<const char*> parameters = {}) {
    if (!object) return nullptr;
    auto* type = runtime.Functions().il2cpp_object_get_class(object);
    return type ? runtime.FindMethodBySignature(type, name, parameters) : nullptr;
}
bool StructBool(const Context& runtime, const Method* method, Object* boxed, bool& output) {
    if (!method || !boxed) return false;
    auto* self = runtime.Functions().il2cpp_object_unbox(boxed);
    Object* result{};
    if (!self || !runtime.Invoke(method, reinterpret_cast<Object*>(self), nullptr, &result) || !result)
        return false;
    auto* storage = runtime.Functions().il2cpp_object_unbox(result);
    if (!storage) return false;
    std::memcpy(&output, storage, sizeof(output));
    return true;
}
bool StructObject(const Context& runtime, const Method* method, Object* boxed, Object*& output) {
    output = nullptr;
    if (!method || !boxed) return false;
    auto* self = runtime.Functions().il2cpp_object_unbox(boxed);
    if (!self || !runtime.Invoke(method, reinterpret_cast<Object*>(self), nullptr, &output) || !output)
        return false;
    return true;
}
void ProbeHuds(ContextData& c, const Context& runtime) {
    const auto& api = runtime.Functions();
    auto log = [&](const std::string& text) {
        if (c.core && c.core->log)
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO, StringView("PROBE_HUD2 " + text));
    };
    auto* getter = MethodAt(c, Call::HudManager);
    Object* manager{};
    if (!getter || !InvokeObject(runtime, getter, nullptr, nullptr, manager) || !manager) {
        log("manager unavailable");
        return;
    }
    Root managerRoot(runtime, manager);
    auto* managerType = api.il2cpp_object_get_class(manager);
    auto* dictField = managerType ? runtime.FindField(managerType, "m_HudDict") : nullptr;
    if (!dictField) { log("m_HudDict field missing"); return; }
    Object* dict{};
    api.il2cpp_field_get_value(manager, dictField, &dict);
    if (!dict) { log("m_HudDict null"); return; }
    Root dictRoot(runtime, dict);
    Object* values{};
    if (!InvokeObject(runtime, MemberMethod(runtime, dict, "get_Values", {}), dict, nullptr, values) || !values) {
        log("values unavailable");
        return;
    }
    Root valuesRoot(runtime, values);
    Object* enumerator{};
    auto* valuesSelf = api.il2cpp_object_unbox(values);
    auto* getEnumerator = MemberMethod(runtime, values, "GetEnumerator", {});
    if (!valuesSelf || !getEnumerator ||
        !runtime.Invoke(getEnumerator, reinterpret_cast<Object*>(valuesSelf), nullptr, &enumerator) ||
        !enumerator) {
        log("enumerator unavailable");
        return;
    }
    Root enumeratorRoot(runtime, enumerator);
    auto* move = MemberMethod(runtime, enumerator, "MoveNext", {});
    auto* current = MemberMethod(runtime, enumerator, "get_Current", {});
    if (!move || !current) { log("enumerator methods missing"); return; }
    log("enumerator ready");
    int count = 0;
    for (int index = 0; index < 256; ++index) {
        bool more{};
        if (!StructBool(runtime, move, enumerator, more) || !more) break;
        Object* pair{};
        if (!StructObject(runtime, current, enumerator, pair) || !pair) continue;
        Root pairRoot(runtime, pair);
        auto* pairSelf = api.il2cpp_object_unbox(pair);
        Object* entity{};
        if (!pairSelf || !runtime.Invoke(MemberMethod(runtime, pair, "get_Value", {}),
                                         reinterpret_cast<Object*>(pairSelf), nullptr, &entity) || !entity)
            continue;
        Root entityRoot(runtime, entity);
        auto* entityType = api.il2cpp_object_get_class(entity);
        if (!entityType) continue;
        auto* typeField = runtime.FindField(entityType, "<HudType>k__BackingField");
        auto* dataField = runtime.FindField(entityType, "<DataHandler>k__BackingField");
        std::int32_t hudType{};
        if (typeField) api.il2cpp_field_get_value(entity, typeField, &hudType);
        Object* data{};
        if (dataField) api.il2cpp_field_get_value(entity, dataField, &data);
        Root dataRoot(runtime, data);
        std::int32_t configId{};
        bool hasToken{};
        Vec3 position{};
        if (data) {
            auto* dataType = api.il2cpp_object_get_class(data);
            auto* configField = runtime.FindField(dataType, "<HudConfigId>k__BackingField");
            auto* tokenField = runtime.FindField(dataType, "<UserToken>k__BackingField");
            auto* attachField = runtime.FindField(dataType, "<AttachedInfo>k__BackingField");
            if (configField) api.il2cpp_field_get_value(data, configField, &configId);
            Object* token{};
            if (tokenField) api.il2cpp_field_get_value(data, tokenField, &token);
            hasToken = token != nullptr;
            if (attachField) {
                std::array<std::byte, 256> attach{};
                api.il2cpp_field_get_value(data, attachField, attach.data());
                Object* target{};
                std::memcpy(&target, attach.data() + 16, sizeof(target));
                if (target) {
                    auto* transformType = api.il2cpp_object_get_class(target);
                    auto* getPosition = transformType
                        ? runtime.FindMethodBySignature(transformType, "get_position", {}) : nullptr;
                    if (!getPosition ||
                        !Value(runtime, getPosition, target, nullptr, position)) {
                        position = {};
                    }
                }
            }
        }
        char text[256];
        std::snprintf(text, sizeof(text), "type=%d config=%d token=%d pos=(%.1f,%.1f,%.1f)",
                      hudType, configId, hasToken ? 1 : 0, position.x, position.y, position.z);
        log(text);
        ++count;
    }
    log("entries=" + std::to_string(count));
}

void ProbeHuds2(ContextData& c, const Context& runtime) {
    const auto& api = runtime.Functions();
    auto log = [&](const std::string& text) {
        if (c.core && c.core->log)
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO, StringView("PROBE_HUD3 " + text));
    };
    auto* getter = MethodAt(c, Call::HudManager);
    Object* manager{};
    if (!getter || !InvokeObject(runtime, getter, nullptr, nullptr, manager) || !manager) {
        log("manager unavailable"); return;
    }
    Root managerRoot(runtime, manager);
    auto* managerType = api.il2cpp_object_get_class(manager);
    auto* dictField = managerType ? runtime.FindField(managerType, "m_HudDict") : nullptr;
    Object* dict{};
    if (dictField) api.il2cpp_field_get_value(manager, dictField, &dict);
    if (!dict) { log("m_HudDict null"); return; }
    Root dictRoot(runtime, dict);
    std::int32_t count{};
    if (!Value(runtime, MemberMethod(runtime, dict, "get_Count", {}), dict, nullptr, count)) {
        log("count unavailable"); return;
    }
    log("count=" + std::to_string(count));
    Object* values{};
    if (!InvokeObject(runtime, MemberMethod(runtime, dict, "get_Values", {}), dict, nullptr, values) || !values) {
        log("values unavailable"); return;
    }
    Root valuesRoot(runtime, values);
    auto* valuesType = api.il2cpp_object_get_class(values);
    const Method* copyTo{};
    void* methodIterator{};
    while (auto* method = valuesType ? api.il2cpp_class_get_methods(valuesType, &methodIterator) : nullptr) {
        const char* name = api.il2cpp_method_get_name(method);
        if (name && std::string(name) == "CopyTo" && api.il2cpp_method_get_param_count(method) == 2) {
            copyTo = method; break;
        }
    }
    if (!copyTo) { log("CopyTo missing"); return; }
    HMODULE game = GetModuleHandleW(L"GameAssembly.dll");
    using ArrayNew = Object* (*)(CabbirdIl2CppClassV1*, std::size_t);
    auto arrayNew = game ? reinterpret_cast<ArrayNew>(GetProcAddress(game, "il2cpp_array_new")) : nullptr;
    auto* elementType = runtime.FindClassAnyImage("Lens.Gameplay.Modules.Azur.WorldHud", "HudEntityBase");
    if (!arrayNew || !elementType) { log("array api missing"); return; }
    Object* array = arrayNew(elementType, static_cast<std::size_t>(count));
    if (!array) { log("array creation failed"); return; }
    Root arrayRoot(runtime, array);
    std::int32_t index{};
    void* arguments[]{&array, &index};
    Object* ignored{};
    auto* valuesSelf = api.il2cpp_object_unbox(values);
    if (!valuesSelf || !runtime.Invoke(copyTo, reinterpret_cast<Object*>(valuesSelf), arguments, &ignored)) {
        log("CopyTo invocation failed"); return;
    }
    const auto length = api.il2cpp_array_length(array);
    const auto header = api.il2cpp_array_object_header_size();
    auto** items = reinterpret_cast<Object**>(reinterpret_cast<std::byte*>(array) + header);
    log("array length=" + std::to_string(length) + " header=" + std::to_string(header));
    for (std::uint32_t i = 0; i < length && i < 256; ++i) {
        Object* entity = items[i];
        if (!entity) continue;
        Root entityRoot(runtime, entity);
        auto* entityType = api.il2cpp_object_get_class(entity);
        auto* typeField = entityType ? runtime.FindField(entityType, "<HudType>k__BackingField") : nullptr;
        auto* dataField = entityType ? runtime.FindField(entityType, "<DataHandler>k__BackingField") : nullptr;
        std::int32_t hudType{};
        if (typeField) api.il2cpp_field_get_value(entity, typeField, &hudType);
        Object* data{};
        if (dataField) api.il2cpp_field_get_value(entity, dataField, &data);
        Root dataRoot(runtime, data);
        std::int32_t configId{};
        bool hasToken{};
        Vec3 position{};
        if (data) {
            auto* dataType = api.il2cpp_object_get_class(data);
            auto* configField = runtime.FindField(dataType, "<HudConfigId>k__BackingField");
            auto* tokenField = runtime.FindField(dataType, "<UserToken>k__BackingField");
            auto* attachField = runtime.FindField(dataType, "<AttachedInfo>k__BackingField");
            if (configField) api.il2cpp_field_get_value(data, configField, &configId);
            Object* token{};
            if (tokenField) api.il2cpp_field_get_value(data, tokenField, &token);
            hasToken = token != nullptr;
            if (attachField) {
                std::array<std::byte, 256> attach{};
                api.il2cpp_field_get_value(data, attachField, attach.data());
                Object* target{};
                std::memcpy(&target, attach.data() + 16, sizeof(target));
                if (target) {
                    auto* transformType = api.il2cpp_object_get_class(target);
                    auto* getPosition = transformType
                        ? runtime.FindMethodBySignature(transformType, "get_position", {}) : nullptr;
                    if (!getPosition || !Value(runtime, getPosition, target, nullptr, position)) position = {};
                }
            }
        }
        char text[256];
        std::snprintf(text, sizeof(text), "type=%d config=%d token=%d pos=(%.1f,%.1f,%.1f)",
                      hudType, configId, hasToken ? 1 : 0, position.x, position.y, position.z);
        log(text);
    }
}

void ProbeHudIds(ContextData& c, const Context& runtime) {
    const auto& api = runtime.Functions();
    auto log = [&](const std::string& text) {
        if (c.core && c.core->log)
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO, StringView("PROBE_HUD4 " + text));
    };
    auto* getter = MethodAt(c, Call::HudManager);
    Object* manager{};
    if (!getter || !InvokeObject(runtime, getter, nullptr, nullptr, manager) || !manager) {
        log("manager unavailable"); return;
    }
    Root managerRoot(runtime, manager);
    auto* managerType = api.il2cpp_object_get_class(manager);
    const Method* tryGet{};
    for (auto* currentType = managerType; currentType && !tryGet;
         currentType = api.il2cpp_class_get_parent(currentType)) {
        void* iterator{};
        while (auto* method = api.il2cpp_class_get_methods(currentType, &iterator)) {
            const char* name = api.il2cpp_method_get_name(method);
            if (name && std::string(name) == "TryGetHudEntity" && api.il2cpp_method_get_param_count(method) == 2) {
                tryGet = method; break;
            }
        }
    }
    if (!tryGet) { log("TryGetHudEntity missing"); return; }
    log("scanning ids");
    int found{};
    for (std::int32_t id = 0; id < 512; ++id) {
        Object* entity{};
        void* arguments[]{&id, &entity};
        Object* result{};
        if (!runtime.Invoke(tryGet, manager, arguments, &result) || !result) continue;
        auto* storage = api.il2cpp_object_unbox(result);
        bool ok{};
        if (!storage) continue;
        std::memcpy(&ok, storage, sizeof(ok));
        if (!ok || !entity) continue;
        ++found;
        Root entityRoot(runtime, entity);
        auto* entityType = api.il2cpp_object_get_class(entity);
        auto* typeField = entityType ? runtime.FindField(entityType, "<HudType>k__BackingField") : nullptr;
        auto* dataField = entityType ? runtime.FindField(entityType, "<DataHandler>k__BackingField") : nullptr;
        std::int32_t hudType{};
        if (typeField) api.il2cpp_field_get_value(entity, typeField, &hudType);
        Object* data{};
        if (dataField) api.il2cpp_field_get_value(entity, dataField, &data);
        Root dataRoot(runtime, data);
        std::int32_t configId{};
        bool hasToken{};
        Vec3 position{};
        if (data) {
            auto* dataType = api.il2cpp_object_get_class(data);
            auto* configField = runtime.FindField(dataType, "<HudConfigId>k__BackingField");
            auto* tokenField = runtime.FindField(dataType, "<UserToken>k__BackingField");
            auto* attachField = runtime.FindField(dataType, "<AttachedInfo>k__BackingField");
            if (configField) api.il2cpp_field_get_value(data, configField, &configId);
            Object* token{};
            if (tokenField) api.il2cpp_field_get_value(data, tokenField, &token);
            hasToken = token != nullptr;
            if (attachField) {
                std::array<std::byte, 256> attach{};
                api.il2cpp_field_get_value(data, attachField, attach.data());
                Object* target{};
                std::memcpy(&target, attach.data() + 16, sizeof(target));
                if (target) {
                    auto* transformType = api.il2cpp_object_get_class(target);
                    auto* getPosition = transformType
                        ? runtime.FindMethodBySignature(transformType, "get_position", {}) : nullptr;
                    if (!getPosition || !Value(runtime, getPosition, target, nullptr, position)) position = {};
                }
            }
        }
        char text[256];
        std::snprintf(text, sizeof(text), "id=%d type=%d config=%d token=%d pos=(%.1f,%.1f,%.1f)",
                      id, hudType, configId, hasToken ? 1 : 0, position.x, position.y, position.z);
        log(text);
    }
    log("found=" + std::to_string(found));
}

void ProbeMapMethods(ContextData& c, const Context& runtime) {
    const auto& api = runtime.Functions();
    auto log = [&](const std::string& text) {
        if (c.core && c.core->log)
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO, StringView("PROBE_MAP " + text));
    };
    const struct { const char* ns; const char* name; } classes[] = {
        {"Azur.Gameplay.World", "WorldMapMgr"},
        {"Lens.Gameplay.UI", "MapNodeBase"},
        {"Lens.Gameplay.UI", "MapKiboEggNode"},
        {"Lens.Gameplay.UI.Map", "MapBuilderData"},
        {"Lens.Gameplay.UI", "MapBuilderData"},
        {"Lens.Gameplay.UI", "PageBigMap"},
        {"Lens.Gameplay.UI", "PageBigMap_KiboEggMapNode"},
        {"Lens.Gameplay.UI", "MapStore"},
        {"Lens.Gameplay.UI", "MapStore_KiboEggMapNode"},
        {"Lens.Gameplay.UI", "PageBigMap_KiboEggMapNode"}
    };
    for (const auto& candidate : classes) {
        auto* type = runtime.FindClassAnyImage(candidate.ns, candidate.name);
        if (!type) { log(std::string("missing ") + candidate.ns + "." + candidate.name); continue; }
        log(std::string("class ") + candidate.ns + "." + candidate.name);
        {
            HMODULE module = GetModuleHandleW(L"GameAssembly.dll");
            using GetFieldsFn = Field* (*)(CabbirdIl2CppClassV1*, void**);
            using GetNameFn = const char* (*)(Field*);
            using GetTypeFn = CabbirdIl2CppTypeV1* (*)(Field*);
            using GetOffsetFn = std::size_t (*)(Field*);
            auto getFieldsFn = reinterpret_cast<GetFieldsFn>(GetProcAddress(module, "il2cpp_class_get_fields"));
            auto getNameFn = reinterpret_cast<GetNameFn>(GetProcAddress(module, "il2cpp_field_get_name"));
            auto getTypeFn = reinterpret_cast<GetTypeFn>(GetProcAddress(module, "il2cpp_field_get_type"));
            auto getOffsetFn = reinterpret_cast<GetOffsetFn>(GetProcAddress(module, "il2cpp_field_get_offset"));
            if (getFieldsFn && getNameFn && getTypeFn && getOffsetFn) {
                void* fieldIterator{};
                while (auto* field = getFieldsFn(type, &fieldIterator)) {
                    const char* fname = getNameFn(field);
                    if (!fname) continue;
                    log(std::string("FIELD ") + candidate.name + "." + fname + " : " +
                        runtime.TypeName(getTypeFn(field)) + " offset=" + std::to_string(getOffsetFn(field)));
                }
            }
        }
        void* signatureIterator{};
        while (auto* method = api.il2cpp_class_get_methods(type, &signatureIterator)) {
            const char* name = api.il2cpp_method_get_name(method);
            if (!name) continue;
            const std::string methodName(name);
            if (methodName != "FindNearestCollectionNode" && methodName != "SetShow" &&
                methodName != "CheckShow" && methodName != "GetMapCollectionDict") continue;
            auto paramName = reinterpret_cast<const char* (*)(const Method*, std::uint32_t)>(
                GetProcAddress(GetModuleHandleW(L"GameAssembly.dll"), "il2cpp_method_get_param_name"));
            std::string sig = std::string("SIG ") + candidate.name + "." + methodName + " params=";
            for (std::uint32_t i = 0; i < api.il2cpp_method_get_param_count(method); ++i) {
                if (i) sig += ", ";
                sig += runtime.TypeName(api.il2cpp_method_get_param(method, i));
                if (paramName) sig += " " + std::string(paramName(method, i) ? paramName(method, i) : "?");
            }
            log(sig);
        }
        void* iterator{};
        int methods{};
        while (auto* method = api.il2cpp_class_get_methods(type, &iterator)) {
            if (methods++ > 160) break;
            const char* name = api.il2cpp_method_get_name(method);
            if (!name) continue;
            char text[256];
            std::snprintf(text, sizeof(text), "method %s params=%u ret=%s", name,
                          api.il2cpp_method_get_param_count(method),
                          runtime.TypeName(api.il2cpp_method_get_return_type(method)).c_str());
            log(text);
        }
    }
}

std::string ObjectClass(const Context& runtime, Object* object) {
    if (!object) return "null";
    const auto& api = runtime.Functions();
    auto* type = api.il2cpp_object_get_class(object);
    return type ? runtime.TypeName(api.il2cpp_class_get_type(type)) : std::string("?");
}

void ProbeClassShape(ContextData& c, const Context& runtime, const char* namespaze, const char* klass) {
    const auto& api = runtime.Functions();
    auto* type = runtime.FindClassAnyImage(namespaze, klass);
    if (!type) {
        ProbeLog(c, std::string("CLASS-MISSING ") + namespaze + "." + klass);
        return;
    }
    HMODULE game = GetModuleHandleW(L"GameAssembly.dll");
    using ParamName = const char* (*)(const Method*, std::uint32_t);
    auto paramName = game ? reinterpret_cast<ParamName>(GetProcAddress(game, "il2cpp_method_get_param_name")) : nullptr;
    auto* parent = api.il2cpp_class_get_parent(type);
    ProbeLog(c, std::string("CLASS ") + namespaze + "." + klass +
                " parent=" + (parent ? runtime.TypeName(api.il2cpp_class_get_type(parent)) : std::string("none")));
    void* iterator{};
    int methods{};
    while (auto* method = api.il2cpp_class_get_methods(type, &iterator)) {
        if (++methods > 200) break;
        const char* name = api.il2cpp_method_get_name(method);
        if (!name) continue;
        std::string text = std::string("  M ") + name + "(";
        const auto count = api.il2cpp_method_get_param_count(method);
        for (std::uint32_t index = 0; index < count; ++index) {
            if (index) text += ", ";
            text += runtime.TypeName(api.il2cpp_method_get_param(method, index));
            if (paramName) {
                const char* parameter = paramName(method, index);
                if (parameter && *parameter) text += std::string(" ") + parameter;
            }
        }
        text += ") -> " + runtime.TypeName(api.il2cpp_method_get_return_type(method));
        ProbeLog(c, text);
    }
}

void ProbeClassFields(ContextData& c, const Context& runtime, const char* namespaze, const char* klass) {
    const auto& api = runtime.Functions();
    auto* type = runtime.FindClassAnyImage(namespaze, klass);
    if (!type) return;
    HMODULE game = GetModuleHandleW(L"GameAssembly.dll");
    using GetFields = Field* (*)(CabbirdIl2CppClassV1*, void**);
    using GetName = const char* (*)(Field*);
    using GetOffset = std::size_t (*)(Field*);
    auto getFields = game ? reinterpret_cast<GetFields>(GetProcAddress(game, "il2cpp_class_get_fields")) : nullptr;
    auto getName = game ? reinterpret_cast<GetName>(GetProcAddress(game, "il2cpp_field_get_name")) : nullptr;
    auto getOffset = game ? reinterpret_cast<GetOffset>(GetProcAddress(game, "il2cpp_field_get_offset")) : nullptr;
    if (!getFields || !getName) return;
    void* iterator{};
    while (auto* field = getFields(type, &iterator)) {
        const char* name = getName(field);
        if (!name) continue;
        char text[512];
        std::snprintf(text, sizeof(text), "  F %s : %s off=0x%llu static=%d", name,
                      runtime.TypeName(api.il2cpp_field_get_type(field)).c_str(),
                      static_cast<unsigned long long>(getOffset ? getOffset(field) : 0),
                      (api.il2cpp_field_get_flags(field) & 0x10u) != 0 ? 1 : 0);
        ProbeLog(c, text);
    }
}

std::vector<std::int32_t> DictionaryIntKeys(const Context& runtime, Object* dict) {
    std::vector<std::int32_t> keys;
    if (!dict) return keys;
    const auto& api = runtime.Functions();
    auto* type = api.il2cpp_object_get_class(dict);
    auto* getKeys = runtime.FindMethodBySignature(type, "get_Keys", {});
    Object* keysObject{};
    if (!getKeys || !runtime.Invoke(getKeys, dict, nullptr, &keysObject) || !keysObject) return keys;
    Root keysRoot(runtime, keysObject);
    auto* keysType = api.il2cpp_object_get_class(keysObject);
    auto* countMethod = runtime.FindMethodBySignature(keysType, "get_Count", {});
    std::int32_t count{};
    if (!countMethod || !Value(runtime, countMethod, keysObject, nullptr, count) || count <= 0 || count > 4096)
        return keys;
    auto* copy = runtime.FindMethodBySignature(keysType, "CopyTo", {"System.Int32[]", "System.Int32"});
    HMODULE game = GetModuleHandleW(L"GameAssembly.dll");
    using ArrayNew = Object* (*)(CabbirdIl2CppClassV1*, std::size_t);
    auto arrayNew = game ? reinterpret_cast<ArrayNew>(GetProcAddress(game, "il2cpp_array_new")) : nullptr;
    auto* intClass = runtime.FindClassAnyImage("System", "Int32");
    if (copy && arrayNew && intClass) {
        Object* array = arrayNew(intClass, static_cast<std::size_t>(count));
        if (array) {
            Root arrayRoot(runtime, array);
            std::int32_t start{};
            void* arguments[]{&array, &start};
            Object* ignored{};
            if (runtime.Invoke(copy, keysObject, arguments, &ignored)) {
                const auto header = api.il2cpp_array_object_header_size();
                auto* data = reinterpret_cast<const std::int32_t*>(
                    reinterpret_cast<const std::byte*>(array) + header);
                keys.assign(data, data + count);
                return keys;
            }
        }
    }
    auto* getEnumerator = runtime.FindMethodBySignature(keysType, "GetEnumerator", {});
    Object* enumerator{};
    if (!getEnumerator || !runtime.Invoke(getEnumerator, keysObject, nullptr, &enumerator) || !enumerator)
        return keys;
    Root enumeratorRoot(runtime, enumerator);
    auto* enumeratorType = api.il2cpp_object_get_class(enumerator);
    auto* move = runtime.FindMethodBySignature(enumeratorType, "MoveNext", {});
    auto* current = runtime.FindMethodBySignature(enumeratorType, "get_Current", {});
    if (!move || !current) return keys;
    for (std::int32_t index = 0; index < count; ++index) {
        bool more{};
        if (!StructBool(runtime, move, enumerator, more) || !more) break;
        std::int32_t key{};
        if (!Value(runtime, current, enumerator, nullptr, key)) break;
        keys.push_back(key);
    }
    return keys;
}

Object* DictionaryValue(const Context& runtime, Object* dict, std::int32_t key, const char* keyType) {
    auto* type = runtime.Functions().il2cpp_object_get_class(dict);
    HMODULE module = GetModuleHandleW(L"GameAssembly.dll");
    using MethodFromName = const Method* (*)(CabbirdIl2CppClassV1*, const char*, int);
    auto methodFromName = module
        ? reinterpret_cast<MethodFromName>(GetProcAddress(module, "il2cpp_class_get_method_from_name"))
        : nullptr;
    const Method* get = methodFromName ? methodFromName(type, "get_Item", 1) : nullptr;
    if (!get) return nullptr;
    std::int32_t keyValue = key;
    void* arguments[]{&keyValue};
    Object* result{};
    return runtime.Invoke(get, dict, arguments, &result) ? result : nullptr;
}

void ProbeHudDefines(ContextData& c, const Context& runtime) {
    const auto& api = runtime.Functions();
    auto* define = runtime.FindClassAnyImage("Lens.Gameplay.Modules.Azur.WorldHud", "WorldHudDefine");
    if (!define) {
        ProbeLog(c, "WorldHudDefine missing");
        return;
    }
    const char* kEnum = "Lens.Gameplay.Modules.Azur.WorldHud.WorldHudDefine.EWorldHudType";
    const struct { const char* field; int kind; } entries[] = {
        {"ResourcePath", 0}, {"HudSysDefaultConfigMap", 1}};
    for (const auto& entry : entries) {
        auto* field = runtime.FindField(define, entry.field);
        if (!field) {
            auto* managerType = runtime.FindClassAnyImage("Lens.Gameplay.Modules.Azur.WorldHud", "WorldHudManager");
            if (managerType) field = runtime.FindField(managerType, entry.field);
        }
        if (!field) {
            ProbeLog(c, std::string("DEFINE missing ") + entry.field);
            continue;
        }
        Object* dict{};
        api.il2cpp_field_static_get_value(field, &dict);
        if (!dict) {
            ProbeLog(c, std::string("DEFINE null ") + entry.field);
            continue;
        }
        Root root(runtime, dict);
        const auto keys = DictionaryIntKeys(runtime, dict);
        ProbeLog(c, std::string("DEFINE ") + entry.field + " count=" + std::to_string(keys.size()));
        for (const auto key : keys) {
            Object* value = DictionaryValue(runtime, dict, key, kEnum);
            if (!value) continue;
            if (entry.kind == 0) {
                const auto text = runtime.ReadString(value, 160);
                ProbeLog(c, "  " + std::to_string(key) + " -> " + (text ? *text : std::string()));
            } else {
                const auto* storage = api.il2cpp_object_unbox(value);
                std::int32_t number{};
                if (storage) std::memcpy(&number, storage, sizeof(number));
                ProbeLog(c, "  " + std::to_string(key) + " -> " + std::to_string(number));
            }
        }
    }
}

void ProbeHudUsed(ContextData& c, const Context& runtime) {
    const auto& api = runtime.Functions();
    Object* manager{};
    if (!InvokeObject(runtime, MethodAt(c, Call::HudManager), nullptr, nullptr, manager) || !manager) return;
    Root managerRoot(runtime, manager);
    auto* managerType = api.il2cpp_object_get_class(manager);
    const Method* getUsed = runtime.FindMethod(managerType, "GetUsedHud", 1);
    if (!getUsed) {
        ProbeLog(c, "GetUsedHud missing");
        return;
    }
    HMODULE game = GetModuleHandleW(L"GameAssembly.dll");
    using ClassFromType = CabbirdIl2CppClassV1* (*)(const CabbirdIl2CppTypeV1*);
    using ObjectNew = Object* (*)(CabbirdIl2CppClassV1*);
    auto classFromType = game ? reinterpret_cast<ClassFromType>(GetProcAddress(game, "il2cpp_class_from_type")) : nullptr;
    auto objectNew = game ? reinterpret_cast<ObjectNew>(GetProcAddress(game, "il2cpp_object_new")) : nullptr;
    auto* listClass = classFromType ? classFromType(api.il2cpp_method_get_param(getUsed, 0)) : nullptr;
    if (!listClass || !objectNew) {
        ProbeLog(c, "GetUsedHud list class unavailable");
        return;
    }
    Object* list = objectNew(listClass);
    if (!list) {
        ProbeLog(c, "GetUsedHud list allocation failed");
        return;
    }
    Root listRoot(runtime, list);
    if (auto* constructor = runtime.FindMethod(listClass, ".ctor", 0)) {
        Object* ignored{};
        static_cast<void>(runtime.Invoke(constructor, list, nullptr, &ignored));
    }
    void* arguments[]{&list};
    Object* ignored{};
    if (!runtime.Invoke(getUsed, manager, arguments, &ignored)) {
        ProbeLog(c, "GetUsedHud invoke failed");
        return;
    }
    auto* sizeField = runtime.FindField(listClass, "_size");
    auto* itemsField = runtime.FindField(listClass, "_items");
    if (!sizeField || !itemsField) {
        ProbeLog(c, "GetUsedHud list fields missing");
        return;
    }
    std::int32_t size{};
    Object* items{};
    api.il2cpp_field_get_value(list, sizeField, &size);
    api.il2cpp_field_get_value(list, itemsField, &items);
    ProbeLog(c, "USED count=" + std::to_string(size));
    if (!items || size < 0 || size > 512) return;
    Root itemsRoot(runtime, items);
    const auto header = api.il2cpp_array_object_header_size();
    for (std::int32_t index = 0; index < size; ++index) {
        Object* entity{};
        std::memcpy(&entity, reinterpret_cast<const std::byte*>(items) + header +
                                static_cast<std::size_t>(index) * sizeof(void*),
                    sizeof(entity));
        if (!entity) continue;
        Root entityRoot(runtime, entity);
        auto* entityType = api.il2cpp_object_get_class(entity);
        auto* typeField = runtime.FindField(entityType, "<HudType>k__BackingField");
        auto* dataField = runtime.FindField(entityType, "<DataHandler>k__BackingField");
        std::int32_t hudType{};
        if (typeField) api.il2cpp_field_get_value(entity, typeField, &hudType);
        Object* data{};
        if (dataField) api.il2cpp_field_get_value(entity, dataField, &data);
        Root dataRoot(runtime, data);
        std::string text = "USED[" + std::to_string(index) + "] type=" + std::to_string(hudType) +
                           " entity=" + ObjectClass(runtime, entity);
        if (data) {
            auto* dataType = api.il2cpp_object_get_class(data);
            auto* configField = runtime.FindField(dataType, "<HudConfigId>k__BackingField");
            auto* tokenField = runtime.FindField(dataType, "<UserToken>k__BackingField");
            std::int32_t config{};
            if (configField) api.il2cpp_field_get_value(data, configField, &config);
            text += " data=" + ObjectClass(runtime, data) + " config=" + std::to_string(config);
            Object* token{};
            if (tokenField) api.il2cpp_field_get_value(data, tokenField, &token);
            if (token) {
                text += " token=" + ObjectClass(runtime, token);
                auto* tokenClass = api.il2cpp_object_get_class(token);
                for (const char* fieldName : {"ImageSourcePath", "iconPath", "backgroundPath"}) {
                    auto* pathField = runtime.FindField(tokenClass, fieldName);
                    if (!pathField) continue;
                    Object* path{};
                    api.il2cpp_field_get_value(token, pathField, &path);
                    if (!path) continue;
                    const auto value = runtime.ReadString(path, 160);
                    text += std::string(" ") + fieldName + "=" + (value ? *value : std::string());
                }
            }
        }
        ProbeLog(c, text);
    }
}

struct DictionaryItem {
    std::int32_t key{};
    Object* object{};
    std::int32_t number{};
};

std::vector<DictionaryItem> ReadIntDictionary(ContextData& c, const Context& runtime, Object* dict,
                                              bool objectValues) {
    std::vector<DictionaryItem> result;
    if (!dict) return result;
    const auto& api = runtime.Functions();
    auto* type = api.il2cpp_object_get_class(dict);
    auto* entriesField = runtime.FindField(type, "entries");
    auto* countField = runtime.FindField(type, "count");
    if (!entriesField || !countField) {
        ProbeLog(c, "dict fields missing");
        return result;
    }
    std::int32_t count{};
    api.il2cpp_field_get_value(dict, countField, &count);
    Object* entries{};
    api.il2cpp_field_get_value(dict, entriesField, &entries);
    if (!entries || count <= 0 || count > 4096) return result;
    HMODULE game = GetModuleHandleW(L"GameAssembly.dll");
    using ClassFromType = CabbirdIl2CppClassV1* (*)(const CabbirdIl2CppTypeV1*);
    using FieldOffset = std::size_t (*)(Field*);
    auto classFromType = game ? reinterpret_cast<ClassFromType>(GetProcAddress(game, "il2cpp_class_from_type")) : nullptr;
    auto fieldOffset = game ? reinterpret_cast<FieldOffset>(GetProcAddress(game, "il2cpp_field_get_offset")) : nullptr;
    auto* entryType = classFromType ? classFromType(api.il2cpp_field_get_type(entriesField)) : nullptr;
    auto* keyField = entryType ? runtime.FindField(entryType, "key") : nullptr;
    auto* valueField = entryType ? runtime.FindField(entryType, "value") : nullptr;
    if (!keyField || !valueField || !fieldOffset) {
        ProbeLog(c, "dict entry layout missing");
        return result;
    }
    const auto keyOffset = fieldOffset(keyField);
    const auto valueOffset = fieldOffset(valueField);
    const std::size_t entrySize = valueOffset + (objectValues ? sizeof(void*) : sizeof(std::int32_t));
    const auto base = api.il2cpp_array_object_header_size();
    for (std::int32_t index = 0; index < count; ++index) {
        const auto* entry = reinterpret_cast<const std::byte*>(entries) + base +
                            static_cast<std::size_t>(index) * entrySize;
        DictionaryItem item;
        std::memcpy(&item.key, entry + keyOffset, sizeof(item.key));
        if (objectValues) {
            std::memcpy(&item.object, entry + valueOffset, sizeof(item.object));
        } else {
            std::memcpy(&item.number, entry + valueOffset, sizeof(item.number));
        }
        result.push_back(item);
    }
    return result;
}

void ProbeHudMaps2(ContextData& c, const Context& runtime, bool defsOnly) {
    const auto& api = runtime.Functions();
    auto* define = runtime.FindClassAnyImage("Lens.Gameplay.Modules.Azur.WorldHud", "WorldHudDefine");
    auto* managerType = runtime.FindClassAnyImage("Lens.Gameplay.Modules.Azur.WorldHud", "WorldHudManager");
    if (!define) return;
    auto logMap = [&](const char* label, Object* dict, bool objectValues) {
        Root root(runtime, dict);
        const auto items = ReadIntDictionary(c, runtime, dict, objectValues);
        ProbeLog(c, std::string("MAP2 ") + label + " count=" + std::to_string(items.size()));
        for (const auto& item : items) {
            if (objectValues) {
                const auto text = runtime.ReadString(item.object, 200);
                ProbeLog(c, "  " + std::to_string(item.key) + " -> " + (text ? *text : std::string("null")));
            } else {
                ProbeLog(c, "  " + std::to_string(item.key) + " -> " + std::to_string(item.number));
            }
        }
    };
    auto* resourceField = runtime.FindField(define, "ResourcePath");
    if (resourceField) {
        Object* dict{};
        api.il2cpp_field_static_get_value(resourceField, &dict);
        if (dict) logMap("ResourcePath", dict, true);
    }
    auto* defaultField = managerType ? runtime.FindField(managerType, "HudSysDefaultConfigMap") : nullptr;
    if (defaultField) {
        Object* dict{};
        api.il2cpp_field_static_get_value(defaultField, &dict);
        if (dict) logMap("DefaultConfig", dict, false);
    }
    if (defsOnly) return;
    Object* manager{};
    if (!InvokeObject(runtime, MethodAt(c, Call::HudManager), nullptr, nullptr, manager) || !manager) return;
    Root managerRoot(runtime, manager);
    auto* managerClass = api.il2cpp_object_get_class(manager);
    auto* hudField = runtime.FindField(managerClass, "m_HudDict");
    if (!hudField) return;
    Object* hudDict{};
    api.il2cpp_field_get_value(manager, hudField, &hudDict);
    if (!hudDict) {
        ProbeLog(c, "HUD2 dict null");
        return;
    }
    Root hudRoot(runtime, hudDict);
    const auto huds = ReadIntDictionary(c, runtime, hudDict, true);
    ProbeLog(c, "HUD2 entries=" + std::to_string(huds.size()));
    for (const auto& hud : huds) {
        Object* entity = hud.object;
        if (!entity) continue;
        Root entityRoot(runtime, entity);
        auto* entityType = api.il2cpp_object_get_class(entity);
        auto* typeField = runtime.FindField(entityType, "<HudType>k__BackingField");
        auto* dataField = runtime.FindField(entityType, "<DataHandler>k__BackingField");
        std::int32_t hudType{};
        if (typeField) api.il2cpp_field_get_value(entity, typeField, &hudType);
        Object* data{};
        if (dataField) api.il2cpp_field_get_value(entity, dataField, &data);
        Root dataRoot(runtime, data);
        std::string text = "HUD2 id=" + std::to_string(hud.key) + " type=" + std::to_string(hudType) +
                           " entity=" + ObjectClass(runtime, entity);
        if (data) {
            auto* dataType = api.il2cpp_object_get_class(data);
            auto* configField = runtime.FindField(dataType, "<HudConfigId>k__BackingField");
            auto* tokenField = runtime.FindField(dataType, "<UserToken>k__BackingField");
            std::int32_t config{};
            if (configField) api.il2cpp_field_get_value(data, configField, &config);
            text += " data=" + ObjectClass(runtime, data) + " config=" + std::to_string(config);
            Object* token{};
            if (tokenField) api.il2cpp_field_get_value(data, tokenField, &token);
            if (token) {
                text += " token=" + ObjectClass(runtime, token);
                auto* tokenClass = api.il2cpp_object_get_class(token);
                for (const char* fieldName : {"ImageSourcePath", "iconPath", "backgroundPath", "text"}) {
                    auto* pathField = runtime.FindField(tokenClass, fieldName);
                    if (!pathField) continue;
                    Object* path{};
                    api.il2cpp_field_get_value(token, pathField, &path);
                    if (!path) continue;
                    const auto value = runtime.ReadString(path, 160);
                    text += std::string(" ") + fieldName + "=" + (value ? *value : std::string());
                }
            }
        }
        ProbeLog(c, text);
    }
}

void ProbeHudEntries(ContextData& c, const Context& runtime) {
    const auto& api = runtime.Functions();
    Object* manager{};
    if (!InvokeObject(runtime, MethodAt(c, Call::HudManager), nullptr, nullptr, manager) || !manager) {
        ProbeLog(c, "HUD manager unavailable");
        return;
    }
    Root managerRoot(runtime, manager);
    auto* type = api.il2cpp_object_get_class(manager);
    auto* field = runtime.FindField(type, "m_HudDict");
    if (!field) {
        ProbeLog(c, "m_HudDict missing");
        return;
    }
    Object* dict{};
    api.il2cpp_field_get_value(manager, field, &dict);
    if (!dict) {
        ProbeLog(c, "m_HudDict null");
        return;
    }
    Root dictRoot(runtime, dict);
    const auto keys = DictionaryIntKeys(runtime, dict);
    ProbeLog(c, "HUD entries=" + std::to_string(keys.size()));
    for (const auto key : keys) {
        Object* entity = DictionaryValue(runtime, dict, key, "System.Int32");
        if (!entity) continue;
        Root entityRoot(runtime, entity);
        auto* entityType = api.il2cpp_object_get_class(entity);
        auto* typeField = runtime.FindField(entityType, "<HudType>k__BackingField");
        auto* dataField = runtime.FindField(entityType, "<DataHandler>k__BackingField");
        std::int32_t hudType{};
        if (typeField) api.il2cpp_field_get_value(entity, typeField, &hudType);
        Object* data{};
        if (dataField) api.il2cpp_field_get_value(entity, dataField, &data);
        Root dataRoot(runtime, data);
        std::string text = "HUD id=" + std::to_string(key) + " type=" + std::to_string(hudType) +
                           " entity=" + ObjectClass(runtime, entity);
        if (data) {
            auto* dataType = api.il2cpp_object_get_class(data);
            auto* configField = runtime.FindField(dataType, "<HudConfigId>k__BackingField");
            auto* tokenField = runtime.FindField(dataType, "<UserToken>k__BackingField");
            auto* attachField = runtime.FindField(dataType, "<AttachedInfo>k__BackingField");
            std::int32_t config{};
            if (configField) api.il2cpp_field_get_value(data, configField, &config);
            text += " data=" + ObjectClass(runtime, data) + " config=" + std::to_string(config);
            Object* token{};
            if (tokenField) api.il2cpp_field_get_value(data, tokenField, &token);
            if (token) {
                text += " token=" + ObjectClass(runtime, token);
                auto* tokenClass = api.il2cpp_object_get_class(token);
                auto* imageField = runtime.FindField(tokenClass, "ImageSourcePath");
                if (imageField) {
                    Object* image{};
                    api.il2cpp_field_get_value(token, imageField, &image);
                    if (image) {
                        const auto path = runtime.ReadString(image, 160);
                        text += " image=" + (path ? *path : std::string());
                    }
                }
            }
            if (attachField) {
                std::array<std::byte, 128> attach{};
                api.il2cpp_field_get_value(data, attachField, attach.data());
                Object* target{};
                std::memcpy(&target, attach.data() + 16, sizeof(target));
                if (target) {
                    auto* transformType = api.il2cpp_object_get_class(target);
                    auto* getPosition = transformType
                        ? runtime.FindMethodBySignature(transformType, "get_position", {}) : nullptr;
                    Vec3 position{};
                    if (getPosition && Value(runtime, getPosition, target, nullptr, position)) {
                        char buffer[160];
                        std::snprintf(buffer, sizeof(buffer), " pos=(%.1f,%.1f,%.1f)",
                                      position.x, position.y, position.z);
                        text += buffer;
                    }
                }
            }
        }
        ProbeLog(c, text);
    }
}

void ProbeAll(ContextData& c, const Context& runtime) {
    ProbeLog(c, "=== HUD PROBE START ===");
    ProbeHudMaps2(c, runtime, false);
    const struct { const char* ns; const char* name; } classes[] = {
        {"Lens.Gameplay.Modules.Azur.WorldHud", "CommonImgView"},
        {"Lens.Gameplay.Modules.Azur.WorldHud", "CommonImgData"},
        {"Lens.Gameplay.Modules.Azur.WorldHud", "HudDataHandler"},
        {"Lens.Gameplay.Modules.Azur.WorldHud", "HudEntityBase"},
        {"Lens.Gameplay.Modules.Azur.WorldHud", "WorldHudManager"},
        {"Lens.Gameplay.Modules.Azur.WorldHud", "SingleImageData"},
        {"Lens.Gameplay.Modules.Azur.WorldHud", "SingleImageView"},
        {"Lens.Gameplay.Modules.Azur.WorldHud", "WorldHudDefine"},
        {"Lens.Gameplay.Modules.Azur.WorldHud", "WorldHudManager.BuildHUDTemplate"},
        {"Lens.Gameplay.Modules.ScreenGuide", "ScreenGuideManager"},
        {"Lens.Gameplay.Modules.ScreenGuide", "ScreenGuideBaseItem"},
        {"Lens.Gameplay.Modules.ScreenGuide", "ScreenGuideItem"},
        {"Lens.Gameplay.Modules.ScreenGuide", "EGuideIconType"},
        {"Lens.Gameplay.Modules.ScreenGuide", "EScreenGuideLogicType"},
        {"Lens.Gameplay.UI", "NodeTargetInfo"},
        {"Lens.Gameplay.UI", "KiboTrackNodeInfo"},
        {"Lens.Gameplay.UI", "MapStore"},
    };
    for (const auto& entry : classes) {
        ProbeClassShape(c, runtime, entry.ns, entry.name);
        ProbeClassFields(c, runtime, entry.ns, entry.name);
    }
    ProbeLog(c, "=== HUD PROBE END ===");
}

bool Bind(ContextData& c, const Context& runtime) {
    if (c.bound_) return true;
    const auto now = std::chrono::steady_clock::now();
    if (now < c.retryBind_) return false;
    c.retryBind_ = now + std::chrono::seconds(5);
    const auto& api = runtime.Functions();
    c.bindFailure_.clear();
    std::fill(c.methods_.begin(), c.methods_.end(), nullptr);
    for (std::size_t index = 0; index < std::size(kShapes); ++index) {
        const auto& shape = kShapes[index];
        std::vector<CabbirdStringViewV1> parameters;
        for (std::uint32_t parameter = 0; parameter < shape.parameterCount; ++parameter)
            parameters.push_back(StringView(shape.parameters[parameter]));
        const std::string typeName = std::string(shape.namespaze) + "." + shape.klass;
        if (c.metadata) {
            CabbirdUnityMethodRequestV1 request{sizeof(request)};
            request.method_kind =
                shape.isStatic ? CABBIRD_UNITY_METHOD_V1_STATIC : CABBIRD_UNITY_METHOD_V1_INSTANCE;
            request.module_name = StringView("GameAssembly.dll");
            request.type_name = StringView(typeName);
            request.method_name = StringView(shape.method);
            request.return_type = StringView(shape.result);
            request.parameter_types = parameters.empty() ? nullptr : parameters.data();
            request.parameter_count = parameters.size();
            CabbirdUnityMethodResultV1 resolved{sizeof(resolved)};
            static_cast<void>(c.metadata->resolve_method(c.metadata->user, &request, &resolved));
        }
        auto* type = runtime.FindClassAnyImage(shape.namespaze, shape.klass);
        auto* method = type ? FindShapeMethod(runtime, type, shape) : nullptr;
        std::uint32_t implementation{};
        const bool shapeOk =
            method &&
            ((api.il2cpp_method_get_flags(method, &implementation) & 0x10u) != 0) == shape.isStatic &&
            runtime.TypeName(api.il2cpp_method_get_return_type(method)) == shape.result;
        if (!shapeOk) {
            if (!shape.optional) {
                c.bindFailure_ = typeName + "." + shape.method + " runtime shape unavailable";
                return false;
            }
            continue;
        }
        c.methods_[index] = method;
    }
    if (!BindMapField(c, runtime)) {
        c.bindFailure_ = "SceneService.map field unavailable";
        return false;
    }
    BindLocalMapField(c, runtime);
    BindServerMap(c, runtime);
    BindDynamicData(c, runtime);
    BindCameraField(c, runtime);
    BindNativeGuide(c, runtime);
    if (!BindEggType(c, runtime)) {
        c.bindFailure_ = "EWorldObjectType.KiboEgg literal unavailable";
        return false;
    }
    BindItemType(c, runtime);
    BindGuideEnums(c, runtime);
    BindPickup(c, runtime);
    BindPopup(c, runtime);
    const bool positions = MethodAt(c, Call::CreatePosition) != nullptr ||
                           (MethodAt(c, Call::MapTable) && MethodAt(c, Call::RowPosition));
    if (!MethodAt(c, Call::ObjectsClient) && !MethodAt(c, Call::ObjectsWorld) &&
        !MethodAt(c, Call::ObjectsLocal)) {
        c.bindFailure_ = "map object enumeration unavailable";
        return false;
    }
    if (!positions) {
        c.bindFailure_ = "no map position route available";
        return false;
    }
    c.bound_ = true;
    if (!c.probed_) {
        c.probed_ = true;
        ProbeMapMethods(c, runtime);
    }
    if (!c.loggedBound_ && c.core && c.core->log) {
        c.loggedBound_ = true;
        c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO,
                    StringView(std::string("Kibo Egg Markers: runtime method binding succeeded matrix=") +
                               (MethodAt(c, Call::WorldToCamera) ? "1" : "0") + " local=" +
                               (c.localField_ ? "1" : "0") + " server=" +
                               (c.serverField_ ? "1" : "0") + " dynamic=" +
                               (c.dynamicPosField_ ? "1" : "0") + " pickup=" +
                               (c.pickupReady_.load() ? "1" : "0") + " popup=" +
                               (c.popupReady_.load() ? "1" : "0") + " find=" +
                               (MethodAt(c, Call::FindCutin) ? "1" : "0") +
                               (MethodAt(c, Call::FindCutins) ? "1" : "0") +
                               (MethodAt(c, Call::FindAllCutins) ? "1" : "0") + " motion=" +
                               (c.motion ? "1" : "0")));
    }
    return true;
}

bool ReadBool(const Context& runtime, const Method* method, Object* object, std::int32_t id,
              bool fallback) {
    bool value{};
    void* arguments[]{&id};
    return method && Value(runtime, method, object, arguments, value) ? value : fallback;
}

bool ReadServerComplete(ContextData& c, const Context& runtime, Object* map, std::int32_t id,
                        std::int32_t& state) {
    if (!c.serverField_ || !MethodAt(c, Call::ServerComplete) || !map) return false;
    Object* server{};
    runtime.Functions().il2cpp_field_get_value(map, c.serverField_, &server);
    if (!server) return false;
    void* arguments[]{&id};
    return Value(runtime, MethodAt(c, Call::ServerComplete), server, arguments, state);
}

std::string TrimName(std::string name) {
    for (char& character : name) {
        const auto value = static_cast<unsigned char>(character);
        if (value < 0x20 || value == 0x7f) character = ' ';
    }
    while (!name.empty() && name.back() == ' ') name.pop_back();
    if (name.size() > 96) {
        std::size_t length = 96;
        while (length > 0 && (static_cast<unsigned char>(name[length]) & 0xc0u) == 0x80u) --length;
        name.resize(length);
    }
    return name;
}

std::string SpawnerName(ContextData& c, const Context& runtime, std::int32_t spawner) {
    if (spawner <= 0) return {};
    if (const auto found = c.names_.find(spawner); found != c.names_.end()) return found->second;
    std::string name;
    Object* row{};
    bool printError{};
    void* arguments[]{&spawner, &printError};
    if (InvokeObject(runtime, MethodAt(c, Call::SpawnerTable), nullptr, arguments, row)) {
        Root root(runtime, row);
        Object* localized{};
        if (InvokeObject(runtime, MethodAt(c, Call::SpawnerName), root.get(), nullptr, localized)) {
            Root localizedRoot(runtime, localized);
            name = TrimName(ReadString(runtime, MethodAt(c, Call::SpawnerValue), localizedRoot.get()));
        }
    }
    // Many spawner rows have no localized name; the table returns the literal
    // string "0" for them. Treat a pure number as no name so the caller can
    // fall back to a readable egg label.
    bool numeric = !name.empty();
    for (const unsigned char character : name) {
        if (character < '0' || character > '9') {
            numeric = false;
            break;
        }
    }
    if (numeric) name.clear();
    if (!name.empty()) c.names_.emplace(spawner, name);
    return name;
}

bool MapRow(const ContextData& c, const Context& runtime, std::int32_t id, std::int32_t worldId,
            std::int32_t& spawner, Vec3* position) {
    Object* row{};
    void* arguments[]{&id, &worldId};
    if (!InvokeObject(runtime, MethodAt(c, Call::MapTable), nullptr, arguments, row) || !row) return false;
    Root root(runtime, row);
    if (auto* method = MethodAt(c, Call::RowSpawner)) {
        std::int32_t value{};
        if (Value(runtime, method, row, nullptr, value)) spawner = value;
    }
    if (!position) return true;
    if (auto* method = MethodAt(c, Call::RowId)) {
        std::int32_t value{};
        if (!Value(runtime, method, row, nullptr, value) || value != id) return false;
    }
    if (auto* method = MethodAt(c, Call::RowCity)) {
        std::int32_t value{};
        if (!Value(runtime, method, row, nullptr, value) || value != worldId) return false;
    }
    Vec3 value{};
    if (!Value(runtime, MethodAt(c, Call::RowPosition), row, nullptr, value)) return false;
    *position = value;
    return true;
}

// The client's dynamic record is the proof that a world object is spawned
// right now: GetDynamicData returns the live creation record with the actual
// position, independent of model streaming. A matching record also supplies
// the spawner identity that the map table may not contain for dynamic ids.
bool ReadDynamic(ContextData& c, const Context& runtime, Object* map, std::int32_t id,
                 std::int32_t worldId, Vec3& position, std::int32_t& spawner) {
    if (!c.dynamicPosField_ || !c.dynamicMapField_ || !c.dynamicWorldField_ ||
        !c.dynamicSpawnerField_ || !map)
        return false;
    const auto* method = MethodAt(c, Call::Dynamic);
    if (!method) return false;
    Object* row{};
    void* arguments[]{&id};
    if (!InvokeObject(runtime, method, map, arguments, row)) return false;
    Root root(runtime, row);
    const auto& api = runtime.Functions();
    std::int32_t mapId{}, worldMapId{}, value{};
    api.il2cpp_field_get_value(row, c.dynamicWorldField_, &worldMapId);
    api.il2cpp_field_get_value(row, c.dynamicMapField_, &mapId);
    // An empty lookup returns a default row. Only the record that names this
    // object and this world is a spawn record.
    if (worldMapId != id || (mapId != 0 && mapId != worldId)) return false;
    api.il2cpp_field_get_value(row, c.dynamicPosField_, &position);
    api.il2cpp_field_get_value(row, c.dynamicSpawnerField_, &value);
    if (value > 0) spawner = value;
    return true;
}

bool ReadPosition(ContextData& c, const Context& runtime, Object* map, Object* manager,
                  std::int32_t id, std::int32_t worldId, Vec3& position, std::int32_t& spawner,
                  bool& dynamic) {
    dynamic = false;
    bool found{};
    // The dynamic record carries the position the object was actually spawned
    // at, so it wins over the static map anchor when both exist.
    Vec3 live{};
    std::int32_t liveSpawner{};
    if (ReadDynamic(c, runtime, map, id, worldId, live, liveSpawner)) {
        dynamic = true;
        position = live;
        if (liveSpawner > 0) spawner = liveSpawner;
        found = true;
    }
    if (auto* method = MethodAt(c, Call::CreatePosition); method && manager) {
        bool created{};
        Vec3 createdPosition{};
        void* arguments[]{&id, &createdPosition};
        if (Value(runtime, method, manager, arguments, created) && created && !found) {
            position = createdPosition;
            found = true;
        }
    }
    Vec3 fallback{};
    std::int32_t rowSpawner{};
    if (MapRow(c, runtime, id, worldId, rowSpawner, &fallback)) {
        if (spawner <= 0) spawner = rowSpawner;
        if (!found) {
            position = fallback;
            found = true;
        }
    }
    return found && std::isfinite(position.x) && std::isfinite(position.y) &&
           std::isfinite(position.z) && std::abs(position.x) < 1e6f && std::abs(position.y) < 1e6f &&
           std::abs(position.z) < 1e6f;
}

std::shared_ptr<Snapshot> BuildSnapshot(ContextData& c, const Context* runtime, Object* camera,
                                        int width, int height) {
    auto next = std::make_shared<Snapshot>();
    next->worldId = c.worldId_;
    next->state = c.state_;
    next->pixelWidth = static_cast<std::uint32_t>(width);
    next->pixelHeight = static_cast<std::uint32_t>(height);
    Vec3 cameraPosition{};
    Vec3 cameraForward{};
    Vec3 cameraRight{};
    bool haveCameraBasis = false;
    if (runtime && camera && c.cameraGetTransform_ && c.transformGetPosition_ &&
        c.transformGetForward_ && c.transformGetRight_) {
        Object* cameraTransform{};
        if (InvokeObject(*runtime, c.cameraGetTransform_, camera, nullptr, cameraTransform) &&
            cameraTransform) {
            Root cameraTransformRoot(*runtime, cameraTransform);
            haveCameraBasis =
                Value(*runtime, c.transformGetPosition_, cameraTransform, nullptr, cameraPosition) &&
                Value(*runtime, c.transformGetForward_, cameraTransform, nullptr, cameraForward) &&
                Value(*runtime, c.transformGetRight_, cameraTransform, nullptr, cameraRight);
        }
    }
    const auto player = ReadPlayer(c.player);
    next->cameraBasis = haveCameraBasis;
    const bool havePlayer = (player.flags & CABBIRD_UNITY_PLAYER_V1_VALID) != 0 && player.entity_id != 0;
    std::array<float, 16> viewMatrix{};
    bool haveViewMatrix = false;
    if (runtime && camera) {
        if (auto* matrixMethod = MethodAt(c, Call::WorldToCamera))
            haveViewMatrix = Value(*runtime, matrixMethod, camera, nullptr, viewMatrix);
    }
    next->markers.reserve(c.eggs_.size());
    std::uint32_t projected{};
    float nearest{-1.0f};
    for (const auto& egg : c.eggs_) {
        Marker marker = egg;
        if (havePlayer) {
            const double dx = egg.position[0] - player.position[0];
            const double dy = egg.position[1] - player.position[1];
            const double dz = egg.position[2] - player.position[2];
            marker.distance = static_cast<float>(std::sqrt(dx * dx + dy * dy + dz * dz));
            marker.distanceText = std::to_string(static_cast<int>(std::lround(marker.distance))) + "m";
        } else {
            marker.distance = -1.0f;
            marker.distanceText = "--";
        }
        marker.projected = false;
        marker.behind = false;
        marker.dirX = 0.0f;
        marker.dirY = 0.0f;
        if (haveViewMatrix) {
            const float wx = static_cast<float>(egg.position[0]);
            const float wy = static_cast<float>(egg.position[1]);
            const float wz = static_cast<float>(egg.position[2]);
            const float vx = viewMatrix[0] * wx + viewMatrix[4] * wy + viewMatrix[8] * wz +
                             viewMatrix[12];
            const float vz = viewMatrix[2] * wx + viewMatrix[6] * wy + viewMatrix[10] * wz +
                             viewMatrix[14];
            if (false) {
                const float angle = std::atan2(vx, -vz);
                marker.dirX = std::sin(angle);
                marker.dirY = -std::cos(angle);
                marker.behind = true;
            }
        }
        if (runtime && camera && width > 0 && height > 0) {
            Vec3 world{static_cast<float>(egg.position[0]), static_cast<float>(egg.position[1]),
                       static_cast<float>(egg.position[2])};
            Vec3 screen{};
            void* arguments[]{&world};
            if (Value(*runtime, MethodAt(c, Call::Project), camera, arguments, screen) &&
                screen.z > 0.0f && std::isfinite(screen.x) && std::isfinite(screen.y)) {
                marker.screen[0] = screen.x / static_cast<float>(width);
                marker.screen[1] = 1.0f - screen.y / static_cast<float>(height);
                marker.projected = true;
            }
        }
        if (haveCameraBasis) {
            const float dx = static_cast<float>(egg.position[0]) - cameraPosition.x;
            const float dy = static_cast<float>(egg.position[1]) - cameraPosition.y;
            const float dz = static_cast<float>(egg.position[2]) - cameraPosition.z;
            const float forwardDot =
                dx * cameraForward.x + dy * cameraForward.y + dz * cameraForward.z;
            if (forwardDot < 0.0f) {
                const float rightDot = dx * cameraRight.x + dy * cameraRight.y + dz * cameraRight.z;
                const float angle = std::atan2(rightDot, forwardDot);
                marker.dirX = std::sin(angle);
                marker.dirY = -std::cos(angle);
                marker.behind = true;
            }
        }
        if (marker.projected) ++projected;
        if (marker.distance >= 0 && (nearest < 0 || marker.distance < nearest))
            nearest = marker.distance;
        marker.label = marker.distanceText;
        next->markers.push_back(std::move(marker));
    }
    std::sort(next->markers.begin(), next->markers.end(), [](const Marker& left, const Marker& right) {
        if (left.distance < 0) return false;
        if (right.distance < 0) return true;
        return left.distance < right.distance;
    });
    next->total = 0;
    next->uncollected = 0;
    for (const auto& marker : next->markers) {
        if (!marker.active) continue;
        ++next->total;
        if (!marker.complete) ++next->uncollected;
    }
    next->projected = projected;
    next->nearest = nearest;
    return next;
}

void Publish(ContextData& c, const Context* runtime) {
    auto commit = [&](std::shared_ptr<Snapshot> next) {
        if (!c.loggedProjection_ && next->total > 0 && c.core && c.core->log) {
            c.loggedProjection_ = true;
            const std::string nearest = next->nearest >= 0
                ? std::to_string(static_cast<int>(std::lround(next->nearest))) + "m" : "--";
            std::string first;
            for (const auto& marker : next->markers) {
                if (!marker.projected) continue;
                first = std::to_string(marker.screen[0]) + "," + std::to_string(marker.screen[1]);
                break;
            }
            int behind = 0;
            for (const auto& marker : next->markers) if (marker.behind) ++behind;
            const std::string message = "Kibo Egg Markers: eggs=" + std::to_string(next->total) +
                " projected=" + std::to_string(next->projected) + " behind=" + std::to_string(behind) +
                " basis=" + std::to_string(next->cameraBasis ? 1 : 0) +
                " nearest=" + nearest +
                " first=" + first + " camera=" + std::to_string(next->pixelWidth) + "x" +
                std::to_string(next->pixelHeight);
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO, StringView(message));
        }
        c.snapshot.store(std::move(next));
        c.nextPublish_ = std::chrono::steady_clock::now();
    };
    if (runtime) {
        Object* camera{};
        if (c.cameraField_) runtime->Functions().il2cpp_field_static_get_value(c.cameraField_, &camera);
        if (!camera) InvokeObject(*runtime, MethodAt(c, Call::Camera), nullptr, nullptr, camera);
        if (camera) {
            Root cameraRoot(*runtime, camera);
            int width{}, height{};
            if (Value(*runtime, MethodAt(c, Call::PixelWidth), camera, nullptr, width) &&
                Value(*runtime, MethodAt(c, Call::PixelHeight), camera, nullptr, height) &&
                width > 0 && height > 0) {
                commit(BuildSnapshot(c, runtime, camera, width, height));
                return;
            }
        }
    }
    commit(BuildSnapshot(c, nullptr, nullptr, 0, 0));
}

Object* NewManagedString(const Context& runtime, const char* text) {
    HMODULE game = GetModuleHandleW(L"GameAssembly.dll");
    using StringNew = Object* (*)(const char*);
    auto stringNew = game ? reinterpret_cast<StringNew>(GetProcAddress(game, "il2cpp_string_new")) : nullptr;
    return stringNew ? stringNew(text) : nullptr;
}
struct CanvasColor {
    float r{1.0f}, g{1.0f}, b{1.0f}, a{1.0f};
};
struct CanvasVec2 {
    float x{}, y{};
};
struct CanvasRect {
    float x{}, y{}, width{}, height{};
};

Object* ReflectionTypeFromClass(const Context& runtime, CabbirdIl2CppClassV1* klass) {
    const auto& api = runtime.Functions();
    HMODULE game = GetModuleHandleW(L"GameAssembly.dll");
    using ClassImage = CabbirdIl2CppImageV1* (*)(CabbirdIl2CppClassV1*);
    auto classImage = game ? reinterpret_cast<ClassImage>(GetProcAddress(game, "il2cpp_class_get_image")) : nullptr;
    if (!klass || !classImage) return nullptr;
    auto* image = classImage(klass);
    const char* imageName = image ? api.il2cpp_image_get_name(image) : nullptr;
    if (!imageName) return nullptr;
    std::string assembly(imageName);
    const auto dot = assembly.rfind('.');
    if (dot != std::string::npos) assembly.resize(dot);
    std::string qualified = runtime.TypeName(api.il2cpp_class_get_type(klass)) + ", " + assembly;
    auto* typeClass = runtime.FindClassAnyImage("System", "Type");
    auto* getType = typeClass ? runtime.FindMethodBySignature(typeClass, "GetType", {"System.String"}) : nullptr;
    Object* name = NewManagedString(runtime, qualified.c_str());
    if (!getType || !name) return nullptr;
    void* arguments[]{&name};
    Object* result{};
    return runtime.Invoke(getType, nullptr, arguments, &result) ? result : nullptr;
}

Object* ManagedTypeObject(const Context& runtime, CabbirdIl2CppClassV1* klass) {
    if (!klass) return nullptr;
    HMODULE game = GetModuleHandleW(L"GameAssembly.dll");
    using ClassInit = void (*)(CabbirdIl2CppClassV1*);
    auto classInit = game ? reinterpret_cast<ClassInit>(GetProcAddress(game, "il2cpp_runtime_class_init")) : nullptr;
    if (classInit) classInit(klass);
    using TypeObject = Object* (*)(const CabbirdIl2CppTypeV1*);
    auto typeObject = game ? reinterpret_cast<TypeObject>(GetProcAddress(game, "il2cpp_type_get_object")) : nullptr;
    return typeObject ? typeObject(runtime.Functions().il2cpp_class_get_type(klass)) : nullptr;
}

void CanvasLog(ContextData& c, const char* message);

Object* AddUiComponent(ContextData& c, const Context& runtime, Object* owner, CabbirdIl2CppClassV1* klass) {
    if (!owner) return nullptr;
    Root ownerRoot(runtime, owner);
    Object* type = ManagedTypeObject(runtime, klass);
    if (!type) type = ReflectionTypeFromClass(runtime, klass);
    if (!type) { CanvasLog(c, "Kibo Egg Markers: add component type null"); return nullptr; }
    auto* ownerClass = runtime.Functions().il2cpp_object_get_class(owner);
    // IL2CPP exposes several AddComponent wrappers depending on the Unity
    // version; try every one that takes a System.Type until one returns a
    // component.
    {
        const auto& api = runtime.Functions();
        void* methodIterator{};
        while (auto* add = api.il2cpp_class_get_methods(ownerClass, &methodIterator)) {
            const char* name = api.il2cpp_method_get_name(add);
            if (!name) continue;
            const std::string methodName(name);
            if (methodName.find("AddComponent") == std::string::npos) continue;
            if (api.il2cpp_method_get_param_count(add) != 1) continue;
            if (runtime.TypeName(api.il2cpp_method_get_param(add, 0)) != "System.Type") continue;
            void* arguments[]{&type};
            Object* result{};
            Object* exception{};
            const bool ok = runtime.Invoke(add, owner, arguments, &result, &exception);
            if (ok && result) {
                CanvasLog(c, ("Kibo Egg Markers: add component ok " + methodName).c_str());
                return result;
            }
            CanvasLog(c, ("Kibo Egg Markers: add component try " + methodName + " ok=" +
                          std::to_string(ok ? 1 : 0) + " exception=" +
                          std::to_string(exception ? 1 : 0)).c_str());
        }
        CanvasLog(c, "Kibo Egg Markers: add component method null");
        return nullptr;
    }
    auto* add = runtime.FindMethodBySignature(ownerClass, "Internal_AddComponentWithType",
                                              {"System.Type"});
    if (!add) add = runtime.FindMethodBySignature(ownerClass, "AddComponentInternal", {"System.Type"});
    if (!add) add = runtime.FindMethodBySignature(ownerClass, "AddComponent", {"System.Type"});
    if (!add) { CanvasLog(c, "Kibo Egg Markers: add component method null"); return nullptr; }
    std::string typeName = ObjectClass(runtime, type);
    auto* toString = runtime.FindMethod(runtime.Functions().il2cpp_object_get_class(type), "ToString", 0);
    if (toString) {
        Object* text{};
        if (runtime.Invoke(toString, type, nullptr, &text)) {
            const auto message = runtime.ReadString(text, 120);
            if (message) typeName = *message;
        }
    }
    auto typeHandle = runtime.Functions().il2cpp_gchandle_new(type, false);
    void* arguments[]{&type};
    Object* result{};
    Object* exception{};
    const bool invoked = runtime.Invoke(add, owner, arguments, &result, &exception);
    if (typeHandle) runtime.Functions().il2cpp_gchandle_free(typeHandle);
    if (!invoked || !result) {
        std::string detail = "? exception";
        if (exception) {
            detail = ObjectClass(runtime, exception);
            auto* toString = runtime.FindMethod(runtime.Functions().il2cpp_object_get_class(exception),
                                              "ToString", 0);
            Object* text{};
            if (toString && runtime.Invoke(toString, exception, nullptr, &text)) {
                const auto message = runtime.ReadString(text, 200);
                if (message) detail += " " + *message;
            }
        }
        CanvasLog(c, ("Kibo Egg Markers: add component failed " + typeName + " " + detail).c_str());
        return nullptr;
    }
    return result;
}

Object* NewGameObject(ContextData& c, const Context& runtime, const char* name) {
    auto* klass = runtime.FindClassAnyImage("UnityEngine", "GameObject");
    HMODULE game = GetModuleHandleW(L"GameAssembly.dll");
    using ObjectNew = Object* (*)(CabbirdIl2CppClassV1*);
    auto objectNew = game ? reinterpret_cast<ObjectNew>(GetProcAddress(game, "il2cpp_object_new")) : nullptr;
    if (!klass || !objectNew) return nullptr;
    Object* object = objectNew(klass);
    if (!object) return nullptr;
    // Run a real managed constructor so the native GameObject exists before any
    // component call touches it.
    Object* ignored{};
    Object* exception{};
    if (auto* constructor0 = runtime.FindMethod(klass, ".ctor", 0)) {
        if (runtime.Invoke(constructor0, object, nullptr, &ignored, &exception) && !exception) {
            return object;
        }
    }
    Object* text = NewManagedString(runtime, name);
    if (auto* constructor = runtime.FindMethod(klass, ".ctor", 1)) {
        void* arguments[]{&text};
        exception = nullptr;
        if (runtime.Invoke(constructor, object, arguments, &ignored, &exception) && !exception)
            return object;
    }
    CanvasLog(c, "Kibo Egg Markers: gameobject ctor failed");
    return nullptr;
}

bool SetComponentValue(const Context& runtime, Object* object, const char* name, void* value) {
    if (!object) return false;
    Root objectRoot(runtime, object);
    auto* method = runtime.FindMethod(runtime.Functions().il2cpp_object_get_class(object), name, 1);
    if (!method) return false;
    void* arguments[]{value};
    Object* ignored{};
    return runtime.Invoke(method, object, arguments, &ignored);
}

bool SetComponentInt(const Context& runtime, Object* object, const char* name, int value) {
    return SetComponentValue(runtime, object, name, &value);
}
bool SetComponentFloat(const Context& runtime, Object* object, const char* name, float value) {
    return SetComponentValue(runtime, object, name, &value);
}
bool SetComponentBool(const Context& runtime, Object* object, const char* name, bool value) {
    return SetComponentValue(runtime, object, name, &value);
}
bool SetComponentObject(const Context& runtime, Object* object, const char* name, Object* value) {
    return SetComponentValue(runtime, object, name, &value);
}
bool SetComponentVec2(const Context& runtime, Object* object, const char* name, CanvasVec2 value) {
    return SetComponentValue(runtime, object, name, &value);
}
bool SetComponentColor(const Context& runtime, Object* object, const char* name, CanvasColor value) {
    return SetComponentValue(runtime, object, name, &value);
}

Object* GetTransformObject(const Context& runtime, Object* object) {
    if (!object) return nullptr;
    Root objectRoot(runtime, object);
    auto* getter = runtime.FindMethod(runtime.Functions().il2cpp_object_get_class(object), "get_transform", 0);
    Object* transform{};
    return getter && runtime.Invoke(getter, object, nullptr, &transform) ? transform : nullptr;
}

bool SetObjectParent(const Context& runtime, Object* child, Object* parent) {
    auto* transform = GetTransformObject(runtime, child);
    auto* parentTransform = GetTransformObject(runtime, parent);
    if (!transform || !parentTransform) return false;
    auto* method = runtime.FindMethod(runtime.Functions().il2cpp_object_get_class(transform), "SetParent", 1);
    if (!method) return false;
    void* arguments[]{&parentTransform};
    Object* ignored{};
    return runtime.Invoke(method, transform, arguments, &ignored);
}

std::vector<std::uint8_t> ReadBinaryFile(const std::string& path) {
    std::vector<std::uint8_t> data;
    HANDLE file = CreateFileA(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return data;
    LARGE_INTEGER size{};
    if (GetFileSizeEx(file, &size) && size.QuadPart > 0 && size.QuadPart < (1 << 20)) {
        data.resize(static_cast<std::size_t>(size.QuadPart));
        DWORD read{};
        if (!ReadFile(file, data.data(), static_cast<DWORD>(data.size()), &read, nullptr) ||
            read != data.size())
            data.clear();
    }
    CloseHandle(file);
    return data;
}

Object* NewByteArray(const Context& runtime, const std::vector<std::uint8_t>& bytes) {
    auto* byteClass = runtime.FindClassAnyImage("System", "Byte");
    HMODULE game = GetModuleHandleW(L"GameAssembly.dll");
    using ArrayNew = Object* (*)(CabbirdIl2CppClassV1*, std::size_t);
    auto arrayNew = game ? reinterpret_cast<ArrayNew>(GetProcAddress(game, "il2cpp_array_new")) : nullptr;
    if (!byteClass || !arrayNew || bytes.empty()) return nullptr;
    Object* array = arrayNew(byteClass, bytes.size());
    if (!array) return nullptr;
    const auto header = runtime.Functions().il2cpp_array_object_header_size();
    std::memcpy(reinterpret_cast<std::uint8_t*>(array) + header, bytes.data(), bytes.size());
    return array;
}

void DestroyCanvasOverlay(ContextData& c, const Context& runtime) {
    if (!c.canvasRoot_) return;
    const auto& api = runtime.Functions();
    auto* root = api.il2cpp_gchandle_get_target(c.canvasRoot_);
    if (root) {
        auto* objectClass = runtime.FindClassAnyImage("UnityEngine", "Object");
        if (objectClass) {
            auto* destroy = runtime.FindMethod(objectClass, "Destroy", 1);
            if (destroy) {
                void* arguments[]{&root};
                Object* ignored{};
                static_cast<void>(runtime.Invoke(destroy, nullptr, arguments, &ignored));
            }
        }
    }
    for (auto* handle : {&c.canvasRoot_, &c.canvasTexture_, &c.canvasSprite_, &c.canvasIcon_}) {
        if (*handle) {
            api.il2cpp_gchandle_free(*handle);
            *handle = {};
        }
    }
    c.canvasReady_ = false;
    c.canvasTried_ = false;
}

void CanvasLog(ContextData& c, const char* message) {
    if (c.core && c.core->log)
        c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO, StringView(message));
}

void CreateCanvasOverlay(ContextData& c, const Context& runtime) {
    if (c.canvasTried_ || !c.core) return;
    c.canvasTried_ = true;
    CanvasLog(c, "Kibo Egg Markers: canvas create start");
    const auto& api = runtime.Functions();
    auto* goClass = runtime.FindClassAnyImage("UnityEngine", "GameObject");
    auto* canvasClass = runtime.FindClassAnyImage("UnityEngine", "Canvas");
    auto* scalerClass = runtime.FindClassAnyImage("UnityEngine.UI", "CanvasScaler");
    auto* imageClass = runtime.FindClassAnyImage("UnityEngine.UI", "Image");
    auto* textureClass = runtime.FindClassAnyImage("UnityEngine", "Texture2D");
    auto* spriteClass = runtime.FindClassAnyImage("UnityEngine", "Sprite");
    auto* conversionClass = runtime.FindClassAnyImage("UnityEngine", "ImageConversion");
    auto* objectClass = runtime.FindClassAnyImage("UnityEngine", "Object");
    if (!goClass || !canvasClass || !scalerClass || !imageClass || !textureClass ||
        !spriteClass || !conversionClass || !objectClass) {
        if (c.core->log)
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING,
                        StringView("Kibo Egg Markers: canvas classes unavailable"));
        return;
    }
    char directory[1024]{};
    std::size_t directorySize = sizeof(directory);
    if (!c.core->plugin_directory ||
        !Succeeded(c.core->plugin_directory(c.core->user, directory, &directorySize))) {
        if (c.core->log)
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING,
                        StringView("Kibo Egg Markers: canvas plugin directory unavailable"));
        return;
    }
    const auto bytes = ReadBinaryFile(std::string(directory) + "\\assets\\kiboegg_glow.png");
    if (bytes.empty()) {
        if (c.core->log)
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING,
                        StringView("Kibo Egg Markers: canvas icon file unreadable"));
        return;
    }
    if (auto* logGoClass = goClass) {
        void* iterator{};
        int logged = 0;
        while (auto* method = api.il2cpp_class_get_methods(logGoClass, &iterator)) {
            const char* name = api.il2cpp_method_get_name(method);
            if (!name) continue;
            std::string methodName(name);
            if (methodName.find("Add") == std::string::npos) continue;
            if (logged++ >= 12) break;
            CanvasLog(c, ("Kibo Egg Markers: gameobject method " + methodName + "/" +
                          std::to_string(api.il2cpp_method_get_param_count(method))).c_str());
        }
    }
    auto* rendererClass = runtime.FindClassAnyImage("UnityEngine", "CanvasRenderer");
    Object* testCamera{};
    if (rendererClass && InvokeObject(runtime, MethodAt(c, Call::Camera), nullptr, nullptr, testCamera) &&
        testCamera) {
        auto* getGameObject = runtime.FindMethod(runtime.Functions().il2cpp_object_get_class(testCamera),
                                                 "get_gameObject", 0);
        Object* cameraObject{};
        if (getGameObject && runtime.Invoke(getGameObject, testCamera, nullptr, &cameraObject) &&
            cameraObject) {
            Root cameraRoot(runtime, cameraObject);
            Object* cameraComponent = AddUiComponent(c, runtime, cameraObject, rendererClass);
            CanvasLog(c, cameraComponent ? "Kibo Egg Markers: canvas camera add ok"
                                         : "Kibo Egg Markers: canvas camera add fail");
            if (cameraComponent) {
                auto* destroy = runtime.FindMethod(runtime.FindClassAnyImage("UnityEngine", "Object"),
                                                   "Destroy", 1);
                if (destroy) {
                    void* arguments[]{&cameraComponent};
                    Object* ignored{};
                    static_cast<void>(runtime.Invoke(destroy, nullptr, arguments, &ignored));
                }
            }
        }
    }
    Object* root = NewGameObject(c, runtime, "KiboEggCanvas");
    if (!root) { CanvasLog(c, "Kibo Egg Markers: canvas root failed"); return; }
    Root rootRoot(runtime, root);
    Object* rootTransform = GetTransformObject(runtime, root);
    if (!rootTransform) {
        CanvasLog(c, "Kibo Egg Markers: canvas root transform null");
        return;
    }
    CanvasLog(c, ("Kibo Egg Markers: canvas root transform " +
                  ObjectClass(runtime, rootTransform)).c_str());
    auto* addString = runtime.FindMethodBySignature(runtime.Functions().il2cpp_object_get_class(root),
                                                    "AddComponent", {"System.String"});
    if (addString) {
        Object* nameText = NewManagedString(runtime, "CanvasRenderer");
        void* nameArguments[]{&nameText};
        Object* stringComponent{};
        Object* stringException{};
        if (runtime.Invoke(addString, root, nameArguments, &stringComponent, &stringException) &&
            stringComponent)
            CanvasLog(c, "Kibo Egg Markers: canvas string add ok");
        else
            CanvasLog(c, "Kibo Egg Markers: canvas string add fail");
    } else {
        CanvasLog(c, "Kibo Egg Markers: canvas string add missing");
    }
    if (rendererClass) {
        Object* testRenderer = AddUiComponent(c, runtime, root, rendererClass);
        CanvasLog(c, testRenderer ? "Kibo Egg Markers: canvas test add ok"
                                  : "Kibo Egg Markers: canvas test add fail");
    }
    Object* canvas = AddUiComponent(c, runtime, root, canvasClass);
    if (!canvas) { CanvasLog(c, "Kibo Egg Markers: canvas component failed"); return; }
    Root canvasRoot(runtime, canvas);
    static_cast<void>(SetComponentInt(runtime, canvas, "set_renderMode", 0));
    static_cast<void>(SetComponentInt(runtime, canvas, "set_sortingOrder", 30000));
    Object* scaler = AddUiComponent(c, runtime, root, scalerClass);
    if (scaler) {
        static_cast<void>(SetComponentInt(runtime, scaler, "set_uiScaleMode", 0));
        static_cast<void>(SetComponentFloat(runtime, scaler, "set_scaleFactor", 1.0f));
    }
    auto* keep = runtime.FindMethod(objectClass, "DontDestroyOnLoad", 1);
    if (keep) {
        void* arguments[]{&root};
        Object* ignored{};
        static_cast<void>(runtime.Invoke(keep, nullptr, arguments, &ignored));
    }
    Object* byteArray = NewByteArray(runtime, bytes);
    Root byteArrayRoot(runtime, byteArray);
    HMODULE game = GetModuleHandleW(L"GameAssembly.dll");
    using ObjectNew = Object* (*)(CabbirdIl2CppClassV1*);
    auto objectNew = game ? reinterpret_cast<ObjectNew>(GetProcAddress(game, "il2cpp_object_new")) : nullptr;
    if (!byteArray || !objectNew) { CanvasLog(c, "Kibo Egg Markers: canvas byte array failed"); return; }
    Object* texture = objectNew(textureClass);
    if (!texture) { CanvasLog(c, "Kibo Egg Markers: canvas texture failed"); return; }
    Root textureRoot(runtime, texture);
    int size = 128;
    auto* textureCtor = runtime.FindMethod(textureClass, ".ctor", 2);
    if (textureCtor) {
        void* arguments[]{&size, &size};
        Object* ignored{};
        static_cast<void>(runtime.Invoke(textureCtor, texture, arguments, &ignored));
    }
    bool decoded = false;
    auto* loadImage = runtime.FindMethod(conversionClass, "LoadImage", 2);
    if (loadImage) {
        void* arguments[]{&texture, &byteArray};
        Object* result{};
        if (runtime.Invoke(loadImage, nullptr, arguments, &result) && result) {
            auto* storage = api.il2cpp_object_unbox(result);
            if (storage) std::memcpy(&decoded, storage, sizeof(decoded));
        }
    }
    CanvasRect rect{0.0f, 0.0f, static_cast<float>(size), static_cast<float>(size)};
    CanvasVec2 pivot{0.5f, 0.5f};
    Object* sprite{};
    auto* createSprite = runtime.FindMethod(spriteClass, "Create", 3);
    if (createSprite) {
        void* arguments[]{&texture, &rect, &pivot};
        Object* result{};
        if (runtime.Invoke(createSprite, nullptr, arguments, &result)) sprite = result;
    }
    if (!decoded || !sprite) {
        if (c.core->log)
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING,
                        StringView("Kibo Egg Markers: canvas icon decode failed"));
        return;
    }
    Object* icon = NewGameObject(c, runtime, "KiboEggIcon");
    if (!icon) { CanvasLog(c, "Kibo Egg Markers: canvas icon object failed"); return; }
    Root iconRoot(runtime, icon);
    static_cast<void>(SetObjectParent(runtime, icon, root));
    Object* image = AddUiComponent(c, runtime, icon, imageClass);
    if (!image) { CanvasLog(c, "Kibo Egg Markers: canvas image component failed"); return; }
    Root imageRoot(runtime, image);
    static_cast<void>(SetComponentObject(runtime, image, "set_sprite", sprite));
    static_cast<void>(SetComponentColor(runtime, image, "set_color", CanvasColor{1.0f, 1.0f, 1.0f, 1.0f}));
    static_cast<void>(SetComponentBool(runtime, image, "set_raycastTarget", false));
    static_cast<void>(SetComponentBool(runtime, image, "set_preserveAspect", true));
    Object* iconTransform = GetTransformObject(runtime, icon);
    if (iconTransform) {
        CanvasVec2 half{0.5f, 0.5f};
        static_cast<void>(SetComponentVec2(runtime, iconTransform, "set_anchorMin", half));
        static_cast<void>(SetComponentVec2(runtime, iconTransform, "set_anchorMax", half));
        static_cast<void>(SetComponentVec2(runtime, iconTransform, "set_pivot", half));
        static_cast<void>(SetComponentVec2(runtime, iconTransform, "set_sizeDelta", CanvasVec2{128.0f, 128.0f}));
        static_cast<void>(SetComponentVec2(runtime, iconTransform, "set_anchoredPosition", CanvasVec2{0.0f, 0.0f}));
    }
    c.canvasRoot_ = api.il2cpp_gchandle_new(root, false);
    c.canvasTexture_ = api.il2cpp_gchandle_new(texture, false);
    c.canvasSprite_ = api.il2cpp_gchandle_new(sprite, false);
    c.canvasIcon_ = api.il2cpp_gchandle_new(image, false);
    c.canvasReady_ = true;
    if (c.core->log)
        c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO,
                    StringView("Kibo Egg Markers: canvas overlay ready decoded=" +
                               std::to_string(decoded ? 1 : 0) + " sprite=" +
                               std::to_string(sprite ? 1 : 0)));
}

void ProbeHudConfigMap(ContextData& c, const Context& runtime) {
    if (!c.core || !c.core->log) return;
    auto log = [&](const std::string& text) {
        c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO, StringView("HUDMAP " + text));
    };
    const auto& api = runtime.Functions();
    auto* managerType = runtime.FindClassAnyImage("Lens.Gameplay.Modules.Azur.WorldHud", "WorldHudManager");
    auto* defineType = runtime.FindClassAnyImage("Lens.Gameplay.Modules.Azur.WorldHud", "WorldHudDefine");
    if (!managerType && !defineType) { log("types missing"); return; }
    HMODULE game = GetModuleHandleW(L"GameAssembly.dll");
    using GetFields = Field* (*)(CabbirdIl2CppClassV1*, void**);
    using GetName = const char* (*)(Field*);
    using GetOffset = std::size_t (*)(Field*);
    using ClassFromType = CabbirdIl2CppClassV1* (*)(const CabbirdIl2CppTypeV1*);
    auto getFields = game ? reinterpret_cast<GetFields>(GetProcAddress(game, "il2cpp_class_get_fields")) : nullptr;
    auto getName = game ? reinterpret_cast<GetName>(GetProcAddress(game, "il2cpp_field_get_name")) : nullptr;
    auto getOffset = game ? reinterpret_cast<GetOffset>(GetProcAddress(game, "il2cpp_field_get_offset")) : nullptr;
    auto classFromType = game ? reinterpret_cast<ClassFromType>(GetProcAddress(game, "il2cpp_class_from_type")) : nullptr;
    auto dump = [&](const char* label, Object* dict) {
        if (!dict) { log(std::string(label) + " null"); return; }
        Root dictRoot(runtime, dict);
        auto* dictType = api.il2cpp_object_get_class(dict);
        log(std::string(label) + " class=" + runtime.TypeName(api.il2cpp_class_get_type(dictType)));
        if (getFields && getName) {
            void* iterator{};
            int fields = 0;
            while (auto* f = getFields(dictType, &iterator)) {
                const char* name = getName(f);
                if (!name) continue;
                if (++fields > 30) break;
                log(std::string("  field ") + name + " off=" +
                    std::to_string(getOffset ? getOffset(f) : 0) + " type=" +
                    runtime.TypeName(api.il2cpp_field_get_type(f)));
            }
        }
        auto* countField = runtime.FindField(dictType, "count");
        auto* entriesField = runtime.FindField(dictType, "entries");
        if (!countField || !entriesField) {
            countField = runtime.FindField(dictType, "_count");
            entriesField = runtime.FindField(dictType, "_entries");
        }
        if (!countField || !entriesField) { log(std::string(label) + " count/entries missing"); return; }
        std::int32_t count{};
        Object* entries{};
        api.il2cpp_field_get_value(dict, countField, &count);
        api.il2cpp_field_get_value(dict, entriesField, &entries);
        log(std::string(label) + " count=" + std::to_string(count) + " entries=" +
            std::to_string(entries ? 1 : 0));
        if (!entries || count <= 0) return;
        Root entriesRoot(runtime, entries);
        using ElementClass = CabbirdIl2CppClassV1* (*)(CabbirdIl2CppClassV1*);
        auto elementClass = game ? reinterpret_cast<ElementClass>(GetProcAddress(game, "il2cpp_class_get_element_class")) : nullptr;
        auto* entriesClass = api.il2cpp_object_get_class(entries);
        auto* entryType = elementClass && entriesClass ? elementClass(entriesClass) : nullptr;
        if (entryType) {
            log(std::string(label) + " entry class=" + runtime.TypeName(api.il2cpp_class_get_type(entryType)));
            if (getFields && getName) {
                void* entryIterator{};
                int entryFields = 0;
                while (auto* f = getFields(entryType, &entryIterator)) {
                    const char* name = getName(f);
                    if (!name) continue;
                    if (++entryFields > 10) break;
                    log(std::string("  entry field ") + name + " off=" +
                        std::to_string(getOffset ? getOffset(f) : 0) + " type=" +
                        runtime.TypeName(api.il2cpp_field_get_type(f)));
                }
            }
        }
        auto* keyField = entryType ? runtime.FindField(entryType, "key") : nullptr;
        auto* valueField = entryType ? runtime.FindField(entryType, "value") : nullptr;
        if (!keyField || !valueField || !getOffset) { log(std::string(label) + " entry fields missing"); return; }
        const auto keyOffset = getOffset(keyField);
        const auto valueOffset = getOffset(valueField);
        const auto header = api.il2cpp_array_object_header_size();
        const auto valueType = runtime.TypeName(api.il2cpp_field_get_type(valueField));
        const std::size_t valueSize = valueType == "System.Int32" || valueType == "System.Single" ||
                                              valueType == "System.Boolean"
                                          ? 4
                                          : 8;
        std::size_t stride = valueOffset + valueSize;
        if (stride % 8 != 0) stride += 8 - stride % 8;
        log(std::string(label) + " keyOff=" + std::to_string(keyOffset) + " valOff=" +
            std::to_string(valueOffset) + " stride=" + std::to_string(stride));
        log(std::string(label) + " loop start count=" + std::to_string(count) +
            " len=" + std::to_string(api.il2cpp_array_length(entries)) +
            " header=" + std::to_string(header));
        for (std::int32_t index = 0; index < count && index < 40; ++index) {
            log(std::string(label) + " iter " + std::to_string(index));
            const auto* entry = reinterpret_cast<const std::byte*>(entries) + header +
                                static_cast<std::size_t>(index) * stride;
            std::int32_t key{};
            Object* value{};
            std::memcpy(&key, entry + keyOffset, sizeof(key));
            std::memcpy(&value, entry + valueOffset, sizeof(value));
            log("  raw " + std::to_string(index) + " key=" + std::to_string(key) +
                " val=" + std::to_string(value ? 1 : 0));
            if (value && api.il2cpp_object_get_class(value) &&
                runtime.TypeName(api.il2cpp_class_get_type(api.il2cpp_object_get_class(value))) ==
                    "System.String") {
                const auto text = runtime.ReadString(value, 160);
                log(std::string("  ") + std::to_string(key) + " -> " + (text ? *text : std::string()));
            } else if (value) {
                auto* storage = api.il2cpp_object_unbox(value);
                std::int32_t number{};
                if (storage) std::memcpy(&number, storage, sizeof(number));
                log(std::string("  ") + std::to_string(key) + " -> " + std::to_string(number));
            }
        }
    };
    if (managerType) {
        auto* field = runtime.FindField(managerType, "HudSysDefaultConfigMap");
        if (!field && defineType) field = runtime.FindField(defineType, "HudSysDefaultConfigMap");
        if (field) {
            Object* dict{};
            api.il2cpp_field_static_get_value(field, &dict);
            dump("DefaultConfig", dict);
        } else {
            log("DefaultConfig field missing");
        }
    }
    if (defineType) {
        if (auto* field = runtime.FindField(defineType, "ResourcePath")) {
            Object* dict{};
            api.il2cpp_field_static_get_value(field, &dict);
            dump("ResourcePath", dict);
        } else {
            log("ResourcePath field missing");
        }
    }
}

void ProbeHudApi(ContextData& c, const Context& runtime) {
    if (c.probedHudApi_ || !c.core || !c.core->log) return;
    c.probedHudApi_ = true;
    const auto& api = runtime.Functions();
    const auto dump = [&](const char* namespaze, const char* klass) {
        auto* type = runtime.FindClassAnyImage(namespaze, klass);
        if (!type) {
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO,
                        StringView(std::string("HUDAPI missing ") + namespaze + "." + klass));
            return;
        }
        void* iterator{};
        int count{};
        while (auto* method = api.il2cpp_class_get_methods(type, &iterator)) {
            if (++count > 160) break;
            const char* name = api.il2cpp_method_get_name(method);
            if (!name) continue;
            std::string line = std::string("HUDAPI ") + klass + "." + name + "(";
            const auto params = api.il2cpp_method_get_param_count(method);
            for (std::uint32_t index = 0; index < params; ++index) {
                if (index) line += ",";
                line += runtime.TypeName(api.il2cpp_method_get_param(method, index));
            }
            line += ") -> ";
            line += runtime.TypeName(api.il2cpp_method_get_return_type(method));
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO, StringView(line));
        }
    };
    dump("Lens.Gameplay.Modules.Azur.WorldHud", "WorldHudManager");
    dump("Lens.Gameplay.Modules.ScreenGuide", "ScreenGuideManager");
    dump("Azur.Gameplay.WorldScreenHud", "WorldScreenHudManager");
    if (auto* worldType = runtime.FindClassAnyImage("Lens.Gameplay.Modules.Azur", "AzurWorld")) {
        void* iterator{};
        while (auto* method = api.il2cpp_class_get_methods(worldType, &iterator)) {
            const char* name = api.il2cpp_method_get_name(method);
            if (!name) continue;
            const std::string text(name);
            if (text.find("Hud") == std::string::npos && text.find("HUD") == std::string::npos &&
                text.find("Screen") == std::string::npos)
                continue;
            std::string line = std::string("HUDAPI AzurWorld.") + name + " -> " +
                               runtime.TypeName(api.il2cpp_method_get_return_type(method));
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO, StringView(line));
        }
    }
}

void ProbeGuideShapes(ContextData& c, const Context& runtime) {
    if (c.probedGuideShapes_ || !c.core || !c.core->log) return;
    c.probedGuideShapes_ = true;
    const auto& api = runtime.Functions();
    HMODULE game = GetModuleHandleW(L"GameAssembly.dll");
    using GetFields = Field* (*)(CabbirdIl2CppClassV1*, void**);
    using GetName = const char* (*)(Field*);
    auto getFields = game ? reinterpret_cast<GetFields>(GetProcAddress(game, "il2cpp_class_get_fields")) : nullptr;
    auto getName = game ? reinterpret_cast<GetName>(GetProcAddress(game, "il2cpp_field_get_name")) : nullptr;
    if (!getFields || !getName) return;
    const auto logLine = [&](const std::string& text) {
        c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO, StringView(text));
    };
    const auto dumpEnum = [&](const char* namespaze, const char* name) {
        auto* type = runtime.FindClassAnyImage(namespaze, name);
        if (!type) { logLine(std::string("GUIDEAPI missing enum ") + name); return; }
        void* iterator{};
        while (auto* field = getFields(type, &iterator)) {
            const char* fieldName = getName(field);
            if (!fieldName) continue;
            if ((api.il2cpp_field_get_flags(field) & 0x40u) == 0) continue;
            std::int32_t value{};
            api.il2cpp_field_static_get_value(field, &value);
            logLine(std::string("GUIDEAPI enum ") + name + "." + fieldName + "=" + std::to_string(value));
        }
    };
    const auto dumpFields = [&](const char* namespaze, const char* name) {
        auto* type = runtime.FindClassAnyImage(namespaze, name);
        if (!type) { logLine(std::string("GUIDEAPI missing class ") + name); return; }
        void* iterator{};
        while (auto* field = getFields(type, &iterator)) {
            const char* fieldName = getName(field);
            if (!fieldName) continue;
            logLine(std::string("GUIDEAPI field ") + name + "." + fieldName + " type=" +
                    runtime.TypeName(api.il2cpp_field_get_type(field)));
        }
    };
    dumpEnum("Lens.Gameplay.Modules.ScreenGuide", "EScreenGuideLogicType");
    dumpEnum("Lens.Gameplay.Modules.ScreenGuide", "EGuideIconType");
    dumpEnum("Lens.Gameplay.Modules.ScreenGuide", "EScreenGuideShowFlag");
    dumpFields("Lens.Gameplay.Modules.ScreenGuide", "ScreenGuideBaseItem");
    dumpFields("Lens.Gameplay.Modules.ScreenGuide", "ScreenGuideItem");
    dumpFields("Azur.Gameplay.Core", "VarList");
    if (auto* varList = runtime.FindClassAnyImage("Azur.Gameplay.Core", "VarList")) {
        void* iterator{};
        int count{};
        while (auto* method = api.il2cpp_class_get_methods(varList, &iterator)) {
            if (++count > 60) break;
            const char* methodName = api.il2cpp_method_get_name(method);
            if (!methodName) continue;
            std::string line = std::string("GUIDEAPI VarList.") + methodName + "(";
            const auto params = api.il2cpp_method_get_param_count(method);
            for (std::uint32_t index = 0; index < params; ++index) {
                if (index) line += ",";
                line += runtime.TypeName(api.il2cpp_method_get_param(method, index));
            }
            line += ") -> " + runtime.TypeName(api.il2cpp_method_get_return_type(method));
            logLine(line);
        }
    }
}

void TestGuideItem(ContextData& c, const Context& runtime) {
    if (c.guideTested_ || c.eggs_.empty()) return;
    auto* getter = MethodAt(c, Call::GuideManager);
    auto* add = MethodAt(c, Call::GuideAdd);
    auto* factory = MethodAt(c, Call::VarListGet);
    auto* addInt = MethodAt(c, Call::VarListAddInt);
    if (!getter || !add || !factory || !addInt) return;
    c.guideTested_ = true;
    const auto& api = runtime.Functions();
    Object* manager{};
    if (!InvokeObject(runtime, getter, nullptr, nullptr, manager) || !manager) return;
    Object* list{};
    if (!InvokeObject(runtime, factory, nullptr, nullptr, list) || !list) return;
    std::int32_t eggId = c.eggs_.front().id;
    Object* ignored{};
    void* addArgs[]{&eggId};
    if (!runtime.Invoke(addInt, list, addArgs, &ignored)) return;
    std::int32_t logic = c.guideLogicWorldId_;
    std::int32_t show = c.guideShowAll_;
    std::int32_t icon = c.guideIconMain_;
    void* args[]{&logic, &list, &show, &icon};
    Object* item{};
    const bool ok = runtime.Invoke(add, manager, args, &item) && item != nullptr;
    int itemId{};
    if (ok) {
        auto* klass = api.il2cpp_object_get_class(item);
        auto* idField = runtime.FindField(klass, "<ID>k__BackingField");
        if (idField) api.il2cpp_field_get_value(item, idField, &itemId);
    }
    if (c.core && c.core->log) {
        const std::string message = "Kibo Egg Markers: guide item ok=" + std::to_string(ok ? 1 : 0) +
            " id=" + std::to_string(itemId) + " egg=" + std::to_string(eggId) + " logic=" +
            std::to_string(logic) + " show=" + std::to_string(show) + " icon=" + std::to_string(icon);
        c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO, StringView(message));
    }
}

void TestCommonImageHud(ContextData& c, const Context& runtime) {
    if (c.nativeHudRegistered_ || c.eggs_.empty() || !c.fieldSet_) return;
    const auto attemptNow = std::chrono::steady_clock::now();
    if (attemptNow < c.nextNativeHudAttempt_) return;
    c.nextNativeHudAttempt_ = attemptNow + std::chrono::seconds(5);
    auto* method = MethodAt(c, Call::RegisterHud);
    auto* getter = MethodAt(c, Call::HudManager);
    auto* tokenClass = runtime.FindClassAnyImage("Lens.Gameplay.Modules.Azur.WorldHud", "CommonImgUserToken");
    if (!method || !getter || !tokenClass) return;
    Object* manager{};
    if (!InvokeObject(runtime, getter, nullptr, nullptr, manager) || !manager) return;
    Root managerRoot(runtime, manager);
    // Wait until the world HUD config table is initialized; the game loads it
    // during the first seconds of a world entry.
    if (const auto* hudConfig = MethodAt(c, Call::HudConfig)) {
        std::int32_t probeId = 1;
        std::int32_t probeOffset{};
        void* probeArgs[]{&probeId};
        if (!Value(runtime, hudConfig, manager, probeArgs, probeOffset) || probeOffset == 0) return;
    } else {
        return;
    }
    if (++c.nativeHudAttempts_ > 60) {
        c.nativeHudRegistered_ = true;
        if (c.core && c.core->log)
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING,
                        StringView("Kibo Egg Markers: native HUD registration unavailable"));
        return;
    }
    HMODULE game = GetModuleHandleW(L"GameAssembly.dll");
    using ObjectNew = Object* (*)(CabbirdIl2CppClassV1*);
    auto objectNew = game ? reinterpret_cast<ObjectNew>(GetProcAddress(game, "il2cpp_object_new")) : nullptr;
    if (!objectNew) return;
    Object* token = objectNew(tokenClass);
    if (!token) return;
    Root tokenRoot(runtime, token);
    void* iterator{};
    while (auto* constructor = runtime.Functions().il2cpp_class_get_methods(tokenClass, &iterator)) {
        const char* name = runtime.Functions().il2cpp_method_get_name(constructor);
        if (name && std::string(name) == ".ctor" &&
            runtime.Functions().il2cpp_method_get_param_count(constructor) == 0) {
            Object* ignored{};
            runtime.Invoke(constructor, token, nullptr, &ignored);
            break;
        }
    }
    const auto& api = runtime.Functions();
    Object* imagePath = NewManagedString(runtime, "tex_icon_mapnode_kiboegg.webp");
    Root imagePathRoot(runtime, imagePath);
    auto* pathField = runtime.FindField(tokenClass, "ImageSourcePath");
    if (pathField && imagePath) {
        Object* value = imagePath;
        c.fieldSet_(token, pathField, &value);
    }
    auto* scaleField = runtime.FindField(tokenClass, "Scale");
    if (scaleField) {
        Vec3 scale{1.0f, 1.0f, 1.0f};
        c.fieldSet_(token, scaleField, &scale);
    }
    HMODULE gameModule = GetModuleHandleW(L"GameAssembly.dll");
    using ClassFromType = CabbirdIl2CppClassV1* (*)(const CabbirdIl2CppTypeV1*);
    auto classFromType = gameModule ? reinterpret_cast<ClassFromType>(
        GetProcAddress(gameModule, "il2cpp_class_from_type")) : nullptr;
    auto* tokenParam = runtime.Functions().il2cpp_method_get_param(method, 3);
    auto* tokenInterface = classFromType && tokenParam ? classFromType(tokenParam) : nullptr;
    const bool assignable = tokenInterface &&
        runtime.Functions().il2cpp_class_is_assignable_from(tokenInterface, tokenClass);
    if (c.core && c.core->log) {
        std::string message = "Kibo Egg Markers: token iface=" +
            std::to_string(tokenInterface ? 1 : 0) + " assignable=" + std::to_string(assignable ? 1 : 0);
        auto getInterfaces = reinterpret_cast<CabbirdIl2CppClassV1* (*)(CabbirdIl2CppClassV1*, void**)>(
            GetProcAddress(gameModule, "il2cpp_class_get_interfaces"));
        auto className = reinterpret_cast<const char* (*)(CabbirdIl2CppClassV1*)>(
            GetProcAddress(gameModule, "il2cpp_class_get_name"));
        auto classNamespace = reinterpret_cast<const char* (*)(CabbirdIl2CppClassV1*)>(
            GetProcAddress(gameModule, "il2cpp_class_get_namespace"));
        void* interfaceIterator{};
        if (getInterfaces && className && classNamespace) {
            while (auto* implemented = getInterfaces(tokenClass, &interfaceIterator)) {
                message += " iface=" + std::string(classNamespace(implemented)) + "." + className(implemented);
            }
        }
        c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO, StringView(message));
    }
    if (!assignable) return;
    auto* objIndexField = runtime.FindField(tokenClass, "<objIndex>k__BackingField");
    if (objIndexField) {
        std::uint32_t value = 1;
        c.fieldSet_(token, objIndexField, &value);
    }
    auto* versionField = runtime.FindField(tokenClass, "<version>k__BackingField");
    if (versionField) {
        std::int32_t value = 1;
        c.fieldSet_(token, versionField, &value);
    }
    Object* gameObject{};
    Object* targetTransform{};
    auto* gameObjectClass = runtime.FindClassAnyImage("UnityEngine", "GameObject");
    if (gameObjectClass && objectNew) {
        gameObject = objectNew(gameObjectClass);
        if (gameObject) {
            void* methodIterator{};
            const Method* constructor0{};
            const Method* constructorString{};
            while (auto* constructor = runtime.Functions().il2cpp_class_get_methods(gameObjectClass, &methodIterator)) {
                const char* name = runtime.Functions().il2cpp_method_get_name(constructor);
                if (!name || std::string(name) != ".ctor") continue;
                const auto count = runtime.Functions().il2cpp_method_get_param_count(constructor);
                if (count == 0) constructor0 = constructor;
                if (count == 1 && runtime.TypeName(runtime.Functions().il2cpp_method_get_param(constructor, 0)) ==
                        "System.String") constructorString = constructor;
            }
            Object* ignored{};
            if (constructor0) {
                runtime.Invoke(constructor0, gameObject, nullptr, &ignored);
            } else if (constructorString) {
                Object* name = NewManagedString(runtime, "KiboEggHudTarget");
                if (name) {
                    void* arguments[]{&name};
                    runtime.Invoke(constructorString, gameObject, arguments, &ignored);
                }
            }
            auto* transformGetter = runtime.FindMethodBySignature(gameObjectClass, "get_transform", {});
            if (transformGetter) runtime.Invoke(transformGetter, gameObject, nullptr, &targetTransform);
            if (targetTransform) {
                auto* transformClass = runtime.Functions().il2cpp_object_get_class(targetTransform);
                auto* setPosition = transformClass
                    ? runtime.FindMethodBySignature(transformClass, "set_position", {"UnityEngine.Vector3"}) : nullptr;
                Vec3 worldPosition{static_cast<float>(c.eggs_.front().position[0]),
                                   static_cast<float>(c.eggs_.front().position[1]),
                                   static_cast<float>(c.eggs_.front().position[2])};
                if (setPosition) {
                    void* arguments[]{&worldPosition};
                    Object* ignored{};
                    runtime.Invoke(setPosition, targetTransform, arguments, &ignored);
                }
            }
        }
    }
    if (c.core && c.core->log) {
        const std::string message = "Kibo Egg Markers: CommonImage target object=" +
            std::to_string(gameObject ? 1 : 0) + " transform=" + std::to_string(targetTransform ? 1 : 0);
        c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO, StringView(message));
    }
    if (!targetTransform) return;
    // Resolve EWorldHudType.CommonImage from the bound parameter type; the
    // enum is not guaranteed to use sequential literal values.
    std::int32_t hudType{};
    if (auto* param = api.il2cpp_method_get_param(method, 0)) {
        HMODULE gameModule = GetModuleHandleW(L"GameAssembly.dll");
        using ClassFromType = CabbirdIl2CppClassV1* (*)(const CabbirdIl2CppTypeV1*);
        auto classFromType = gameModule
            ? reinterpret_cast<ClassFromType>(GetProcAddress(gameModule, "il2cpp_class_from_type"))
            : nullptr;
        auto* enumClass = classFromType ? classFromType(param) : nullptr;
        if (enumClass) {
            if (auto* literal = runtime.FindField(enumClass, "CommonImage"))
                api.il2cpp_field_static_get_value(literal, &hudType);
        }
    }
    if (hudType == 0) return;
    bool flag = true;
    Quat rotation{};
    // Use the id the game itself assigns to CommonImage world HUDs.
    std::int32_t defaultConfig{};
    std::string configDetail = "dict=0";
    if (auto* defineType = runtime.FindClassAnyImage("Lens.Gameplay.Modules.Azur.WorldHud", "WorldHudDefine")) {
        auto* mapField = runtime.FindField(defineType, "HudSysDefaultConfigMap");
        configDetail = mapField ? "field=1" : "field=0";
        if (mapField) {
            Object* dict{};
            api.il2cpp_field_static_get_value(mapField, &dict);
            if (dict) {
                auto* dictClass = api.il2cpp_object_get_class(dict);
                configDetail += " dict=1";
                void* iterator{};
                while (auto* getter = api.il2cpp_class_get_methods(dictClass, &iterator)) {
                    const char* name = api.il2cpp_method_get_name(getter);
                    if (!name || std::string(name) != "get_Item" ||
                        api.il2cpp_method_get_param_count(getter) != 1)
                        continue;
                    configDetail += " param=" + runtime.TypeName(api.il2cpp_method_get_param(getter, 0));
                    std::int32_t key = hudType;
                    void* arguments[]{&key};
                    std::int32_t value{};
                    const bool ok = Value(runtime, getter, dict, arguments, value);
                    configDetail += " ok=" + std::to_string(ok ? 1 : 0) + " value=" +
                                    std::to_string(value);
                    if (ok) defaultConfig = value;
                    break;
                }
            }
        }
    }
    // Discover valid TDWorldHud config ids; a row with a non-zero table
    // offset is a real config the HUD system can build.
    std::vector<std::int32_t> validConfigs;
    std::string configIds;
    if (const auto* hudConfig = MethodAt(c, Call::HudConfig)) {
        for (std::int32_t id = 1; id <= 512 && validConfigs.size() < 64; ++id) {
            std::int32_t rowOffset{};
            void* arguments[]{&id};
            if (!Value(runtime, hudConfig, manager, arguments, rowOffset) || rowOffset == 0) continue;
            validConfigs.push_back(id);
            if (configIds.size() < 96) configIds += " " + std::to_string(id);
        }
    }
    const Vec3 eggPosition{static_cast<float>(c.eggs_.front().position[0]),
                           static_cast<float>(c.eggs_.front().position[1]),
                           static_cast<float>(c.eggs_.front().position[2])};
    Object* hudRoot{};
    if (auto* rootGetter = MethodAt(c, Call::HudRoot))
        static_cast<void>(InvokeObject(runtime, rootGetter, manager, nullptr, hudRoot));
    Object* hudRootTransform{};
    if (hudRoot) {
        auto* gameObjectClass = api.il2cpp_object_get_class(hudRoot);
        if (auto* getTransform = runtime.FindMethodBySignature(gameObjectClass, "get_transform", {}))
            static_cast<void>(runtime.Invoke(getTransform, hudRoot, nullptr, &hudRootTransform));
    }
    // AttachInfo overload: the game's normal world-HUD attach path.
    const auto attach = [&](std::int32_t configId) -> int {
        const auto* attachMethod = MethodAt(c, Call::RegisterHudAttach);
        if (!attachMethod) return 0;
        AttachInfo info;
        info.target = targetTransform;
        info.autoDestroy = true;
        std::int32_t priority{};
        void* arguments[]{&hudType, &info, &token, &configId, &priority};
        Object* result{};
        if (!runtime.Invoke(attachMethod, manager, arguments, &result) || !result) return 0;
        auto* storage = api.il2cpp_object_unbox(result);
        if (!storage) return 0;
        int id{};
        std::memcpy(&id, storage, sizeof(id));
        return id;
    };
    const auto directAt = [&](std::int32_t configId, Object* parent, const Vec3& position) -> int {
        Vec3 value = position;
        void* arguments[]{&hudType, &value, &rotation, &token, &parent, &configId, &flag};
        Object* result{};
        if (!runtime.Invoke(method, manager, arguments, &result) || !result) return 0;
        auto* storage = api.il2cpp_object_unbox(result);
        if (!storage) return 0;
        int id{};
        std::memcpy(&id, storage, sizeof(id));
        return id;
    };
    int registeredId{};
    int registeredConfig{};
    int registeredVariant{};
    if (defaultConfig > 0) {
        registeredId = attach(defaultConfig);
        if (registeredId != 0) { registeredConfig = defaultConfig; registeredVariant = 3; }
        if (registeredId == 0) {
            registeredId = directAt(defaultConfig, targetTransform, Vec3{});
            if (registeredId != 0) { registeredConfig = defaultConfig; registeredVariant = 0; }
        }
        if (registeredId == 0) {
            registeredId = directAt(defaultConfig, nullptr, eggPosition);
            if (registeredId != 0) { registeredConfig = defaultConfig; registeredVariant = 1; }
        }
        if (registeredId == 0 && hudRootTransform) {
            registeredId = directAt(defaultConfig, hudRootTransform, eggPosition);
            if (registeredId != 0) { registeredConfig = defaultConfig; registeredVariant = 5; }
        }
        if (registeredId == 0 && hudRootTransform) {
            registeredId = directAt(defaultConfig, hudRootTransform, Vec3{});
            if (registeredId != 0) { registeredConfig = defaultConfig; registeredVariant = 6; }
        }
    }
    for (const std::int32_t candidate : validConfigs) {
        if (registeredId != 0) break;
        if (candidate == defaultConfig) continue;
        registeredId = attach(candidate);
        if (registeredId != 0) { registeredConfig = candidate; registeredVariant = 4; }
        if (registeredId != 0) break;
        registeredId = directAt(candidate, targetTransform, Vec3{});
        if (registeredId != 0) { registeredConfig = candidate; registeredVariant = 2; }
        if (registeredId != 0) break;
        if (hudRootTransform) {
            registeredId = directAt(candidate, hudRootTransform, eggPosition);
            if (registeredId != 0) { registeredConfig = candidate; registeredVariant = 7; }
        }
    }
    if (registeredId != 0) c.nativeHudRegistered_ = true;
    if (c.core && c.core->log) {
        const std::string message = "Kibo Egg Markers: CommonImage default=" +
            std::to_string(defaultConfig) + " id=" + std::to_string(registeredId) + " config=" +
            std::to_string(registeredConfig) + " variant=" + std::to_string(registeredVariant) +
            " type=" + std::to_string(hudType) + " root=" + std::to_string(hudRootTransform ? 1 : 0) +
            " valid=" + std::to_string(validConfigs.size()) + "[" + configIds + "] " + configDetail;
        c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO, StringView(message));
    }
}

// Enumerates the KiboEgg objects the client tracks for the current world.
// LocalMap is the client's own object table: unlike the MapService overload it
// reflects the objects this session actually registered, so it does not list
// every slot of the static world table as an existing egg.
bool CollectEggIds(ContextData& c, const Context& runtime, Object* map, Object* local,
                   std::vector<std::int32_t>& ids, bool& fromClient) {
    const auto append = [&](Object* list) {
        Root root(runtime, list);
        const auto& api = runtime.Functions();
        auto* type = api.il2cpp_object_get_class(root.get());
        auto* countMethod = runtime.FindMethodBySignature(type, "get_Count", {});
        auto* itemMethod = runtime.FindMethodBySignature(type, "get_Item", {"System.Int32"});
        std::int32_t count{};
        if (!countMethod || !itemMethod ||
            !Value(runtime, countMethod, root.get(), nullptr, count) || count < 0)
            return false;
        const std::int32_t limit = std::min<std::int32_t>(count, 4096);
        ids.reserve(ids.size() + static_cast<std::size_t>(limit));
        for (std::int32_t index = 0; index < limit; ++index) {
            std::int32_t id{};
            void* arguments[]{&index};
            if (!Value(runtime, itemMethod, root.get(), arguments, id) || id <= 0) continue;
            if (c.seen_.insert(id).second) ids.push_back(id);
        }
        return true;
    };
    if (auto* method = MethodAt(c, Call::ObjectsClient); method && local) {
        std::int32_t type = c.eggType_;
        void* arguments[]{&type};
        Object* list{};
        if (runtime.Invoke(method, local, arguments, &list)) {
            // The client object table lists what this session really registered,
            // unlike the static world table that also lists finished slots.
            fromClient = true;
            if (list) append(list);
            return true;
        }
    }
    if (auto* method = MethodAt(c, Call::ObjectsWorld)) {
        std::int32_t type = c.eggType_;
        std::int32_t world = static_cast<std::int32_t>(c.worldId_);
        void* arguments[]{&world, &type};
        Object* list{};
        if (InvokeObject(runtime, method, map, arguments, list) && append(list)) return true;
    }
    if (auto* method = MethodAt(c, Call::ObjectsLocal)) {
        std::int32_t type = c.eggType_;
        void* arguments[]{&type};
        Object* list{};
        if (InvokeObject(runtime, method, map, arguments, list) && append(list)) return true;
    }
    return false;
}

int CountLocalType(const ContextData& c, const Context& runtime, Object* local,
                   const char* enumName) {
    auto* enumType = runtime.FindClassAnyImage("Lens.Gameplay.Modules.Azur", "EWorldObjectType");
    auto* field = enumType ? runtime.FindField(enumType, enumName) : nullptr;
    const auto* method = MethodAt(c, Call::ObjectsClient);
    if (!field || !method || !local) return -1;
    std::int32_t type{};
    runtime.Functions().il2cpp_field_static_get_value(field, &type);
    void* arguments[]{&type};
    Object* list{};
    if (!runtime.Invoke(method, local, arguments, &list)) return -1;
    if (!list) return 0;
    Root root(runtime, list);
    auto* listType = runtime.Functions().il2cpp_object_get_class(root.get());
    auto* countMethod = runtime.FindMethodBySignature(listType, "get_Count", {});
    std::int32_t count{};
    return countMethod && Value(runtime, countMethod, root.get(), nullptr, count) ? count : -1;
}

// CN world_spawner content ids of pickable Kibo eggs (type 60, pickup
// interaction 30). These are table records from the shipped client data, not
// memory layout; decorative eggs and quest props fall outside these runs.
constexpr std::pair<std::int32_t, std::int32_t> kEggSpawnerRanges[] = {
    {550001, 550034}, {551100, 551124}, {551126, 551136}, {552001, 552010},
    {552012, 552013},
};

bool IsEggSpawner(std::int32_t spawner) {
    for (const auto& range : kEggSpawnerRanges)
        if (spawner >= range.first && spawner <= range.second) return true;
    return false;
}

// CN fixed mating-nest egg world ids, scoped by map: world ids are only unique
// inside one city, and the same number is a lumber yard, mining yard or
// feeding point in another city. They are ordinary world items (spawner
// 90015) rather than KiboEgg map objects and have no TDWorldmap row.
struct NestEggRef {
    std::int32_t world;
    std::int32_t id;
};
constexpr NestEggRef kNestEggs[] = {
    {100, 4800006}, {100, 4800007}, {100, 4800008}, {100, 4800009}, {100, 4800012},
    {100, 4800015}, {100, 4800016}, {100, 4800018}, {100, 4800020}, {100, 4800021},
    {101, 4800024},
};

bool IsNestEgg(std::int32_t worldId, std::int32_t id) {
    for (const auto& nest : kNestEggs)
        if (nest.world == worldId && nest.id == id) return true;
    return false;
}

// Dynamic objects are the random spawn records of the current map. They keep
// the live position and the spawner identity even after the model streamed
// out, which is what makes eggs visible across the whole map rather than only
// near the player.
void CollectDynamicEggs(ContextData& c, const Context& runtime, Object* map,
                        std::uint32_t worldId, std::vector<Marker>& out) {
    const auto* method = MethodAt(c, Call::DynamicObjectsList);
    if (!method || !c.dynamicPosField_) return;
    Object* list{};
    if (!runtime.Invoke(method, map, nullptr, &list) || !list) return;
    Root root(runtime, list);
    const auto& api = runtime.Functions();
    auto* type = api.il2cpp_object_get_class(root.get());
    auto* countMethod = runtime.FindMethodBySignature(type, "get_Count", {});
    auto* itemMethod = runtime.FindMethodBySignature(type, "get_Item", {"System.Int32"});
    std::int32_t count{};
    if (!countMethod || !itemMethod ||
        !Value(runtime, countMethod, root.get(), nullptr, count) || count < 0)
        return;
    const std::int32_t limit = std::min<std::int32_t>(count, 1024);
    for (std::int32_t index = 0; index < limit; ++index) {
        std::int32_t dynamicId{};
        void* indexArgs[]{&index};
        if (!Value(runtime, itemMethod, root.get(), indexArgs, dynamicId)) break;
        Object* row{};
        void* rowArgs[]{&dynamicId};
        if (!InvokeObject(runtime, MethodAt(c, Call::Dynamic), map, rowArgs, row)) continue;
        Root rowRoot(runtime, row);
        std::int32_t worldMapId{}, mapId{}, spawner{};
        api.il2cpp_field_get_value(row, c.dynamicWorldField_, &worldMapId);
        api.il2cpp_field_get_value(row, c.dynamicMapField_, &mapId);
        api.il2cpp_field_get_value(row, c.dynamicSpawnerField_, &spawner);
        if (worldMapId <= 0 || mapId != static_cast<std::int32_t>(worldId)) continue;
        if (!IsEggSpawner(spawner)) continue;
        if (!c.seen_.insert(worldMapId).second) continue;
        Vec3 position{};
        api.il2cpp_field_get_value(row, c.dynamicPosField_, &position);
        if (!std::isfinite(position.x) || !std::isfinite(position.y) ||
            !std::isfinite(position.z))
            continue;
        Marker marker;
        marker.id = worldMapId;
        marker.position[0] = position.x;
        marker.position[1] = position.y;
        marker.position[2] = position.z;
        std::int32_t serverState{-99};
        const bool haveServerState =
            ReadServerComplete(c, runtime, map, worldMapId, serverState);
        marker.complete = haveServerState
                              ? serverState == c.completeState_
                              : ReadBool(runtime, MethodAt(c, Call::Complete), map, worldMapId, false);
        // Only a missing completion answer counts as unknown: a synced
        // "uncollected" state is a real egg, not a stale marker.
        marker.unknown = !haveServerState;
        marker.dynamicSource = true;
        marker.active = true;
        marker.name = SpawnerName(c, runtime, spawner);
        if (marker.complete) ++c.scanComplete_;
        ++c.scanActive_;
        ++c.scanDynamic_;
        out.push_back(std::move(marker));
    }
}

// Fixed mating-nest eggs are Item objects (spawner 90015) without a TDWorldmap
// row, so they are not part of the KiboEgg object list and their position has
// to come from WorldMapMgr.GetWorldMapCreatePos. The CN fixed-egg data names
// these world ids explicitly; decorative eggs (spawner 550000) are not among
// them.
void CollectNestEggs(ContextData& c, const Context& runtime, Object* map, Object* local,
                     Object* manager, std::uint32_t worldId, std::vector<Marker>& out) {
    const std::int32_t city = static_cast<std::int32_t>(worldId);
    if (!c.itemType_ || !local || !manager) return;
    const auto* method = MethodAt(c, Call::ObjectsClient);
    if (!method) return;
    std::int32_t type = c.itemType_;
    void* arguments[]{&type};
    Object* list{};
    if (!runtime.Invoke(method, local, arguments, &list) || !list) return;
    Root root(runtime, list);
    const auto& api = runtime.Functions();
    auto* listType = api.il2cpp_object_get_class(root.get());
    auto* countMethod = runtime.FindMethodBySignature(listType, "get_Count", {});
    auto* itemMethod = runtime.FindMethodBySignature(listType, "get_Item", {"System.Int32"});
    std::int32_t count{};
    if (!countMethod || !itemMethod ||
        !Value(runtime, countMethod, root.get(), nullptr, count) || count < 0)
        return;
    int added{};
    std::string nestStates;
    for (std::int32_t index = 0; index < count; ++index) {
        std::int32_t id{};
        void* indexArgs[]{&index};
        if (!Value(runtime, itemMethod, root.get(), indexArgs, id)) break;
        if (!IsNestEgg(city, id)) continue;
        if (!c.seen_.insert(id).second) continue;
        bool created{};
        Vec3 position{};
        void* createArgs[]{&id, &position};
        if (!Value(runtime, MethodAt(c, Call::CreatePosition), manager, createArgs, created) ||
            !created)
            continue;
        if (!std::isfinite(position.x) || !std::isfinite(position.y) ||
            !std::isfinite(position.z))
            continue;
        Marker marker;
        marker.id = id;
        marker.position[0] = position.x;
        marker.position[1] = position.y;
        marker.position[2] = position.z;
        std::int32_t serverState{-99};
        const bool haveState = ReadServerComplete(c, runtime, map, id, serverState);
        const bool mapComplete = ReadBool(runtime, MethodAt(c, Call::Complete), map, id, false);
        marker.complete = haveState && serverState == c.completeState_
                              ? true
                              : (haveState && serverState == c.incompleteState_ ? false : mapComplete);
        marker.active = true;
        marker.nest = true;
        marker.name = SpawnerName(c, runtime, 90015);
        if (marker.name.empty()) marker.name = c.nestName;
        if (marker.complete) ++c.scanComplete_;
        ++c.scanActive_;
        if (nestStates.size() < 200) {
            nestStates += " " + std::to_string(id) + "=" + std::to_string(serverState) + "/" +
                          std::to_string(mapComplete ? 1 : 0);
        }
        const std::uint32_t packed =
            (static_cast<std::uint32_t>(serverState) << 1) | (mapComplete ? 1u : 0u);
        const auto found = c.nestStateLog_.find(id);
        if (found == c.nestStateLog_.end() || found->second != packed) {
            c.nestStateLog_[id] = packed;
            if (c.core && c.core->log) {
                const std::string change = "Kibo Egg Markers: nest state id=" +
                    std::to_string(id) + " server=" + std::to_string(serverState) +
                    " mapComplete=" + std::to_string(mapComplete ? 1 : 0) +
                    " complete=" + std::to_string(marker.complete ? 1 : 0);
                c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO, StringView(change));
            }
        }
        out.push_back(std::move(marker));
        ++added;
    }
    if (added > 0 && !c.loggedNestCount_ && c.core && c.core->log) {
        c.loggedNestCount_ = true;
        c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO,
                    StringView("Kibo Egg Markers: nest eggs=" + std::to_string(added) +
                               " states" + nestStates));
    }
}

// A nest egg respawns at 04:00 local time. The client reports no completion
// state for nest objects, so a collection is inferred from the egg that was
// sitting next to the nest disappearing while the player is standing there.
bool CollectionExpired(std::time_t collectedAt, std::time_t now) {
    std::tm local{};
    localtime_s(&local, &now);
    local.tm_hour = 4;
    local.tm_min = 0;
    local.tm_sec = 0;
    std::time_t refresh = std::mktime(&local);
    if (now < refresh) {
        local.tm_mday -= 1;
        refresh = std::mktime(&local);
    }
    return collectedAt < refresh;
}

// The nest egg is a once-a-day fixed collectible: standing near the nest
// (within three metres) marks it collected for the day, and every nest
// reappears after the 04:00 refresh.
// The collected set is persisted next to the plugin so a client restart keeps
// the state until the daily reset.
// The host watches the plugin package directory, so persisted progress lives
// under the runtime state directory instead of next to plugin.dll.
std::string NestStatePath(ContextData& c) {
    if (!c.core || !c.core->plugin_directory) return {};
    char directory[1024]{};
    std::size_t size = sizeof(directory);
    if (!Succeeded(c.core->plugin_directory(c.core->user, directory, &size))) return {};
    std::string package(directory);
    while (!package.empty() && (package.back() == '\\' || package.back() == '/'))
        package.pop_back();
    const auto pluginSlash = package.find_last_of("\\/");
    if (pluginSlash == std::string::npos) return {};
    std::string pluginsDirectory = package.substr(0, pluginSlash);
    const auto pluginsSlash = pluginsDirectory.find_last_of("\\/");
    if (pluginsSlash == std::string::npos) return {};
    const std::string runtimeRoot = pluginsDirectory.substr(0, pluginsSlash);
    return runtimeRoot + "\\state\\plugins\\" + kPluginId + "\\nest-state.json";
}

void SaveNestState(ContextData& c) {
    if (!c.nestStateDirty_) return;
    const std::string path = NestStatePath(c);
    if (path.empty()) return;
    Json document;
    document["schemaVersion"] = 1;
    Json& nests = document["nests"];
    for (const auto& entry : c.nestStates_) {
        if (!entry.second.collected) continue;
        nests[std::to_string(entry.first)] = static_cast<long long>(entry.second.collectedAt);
    }
    const std::string text = document.dump();
    if (text == c.lastNestStateJson_) return;
    std::error_code error;
    std::filesystem::create_directories(std::filesystem::path(path).parent_path(), error);
    std::ofstream file(path, std::ios::trunc);
    if (file) {
        file << text;
        c.lastNestStateJson_ = text;
        c.nestStateDirty_ = false;
    }
}

void LoadNestState(ContextData& c) {
    const std::string path = NestStatePath(c);
    if (path.empty()) return;
    std::ifstream file(path);
    if (!file) return;
    const std::string text((std::istreambuf_iterator<char>(file)),
                           std::istreambuf_iterator<char>());
    try {
        const Json document = Json::parse(text);
        if (!document.contains("nests") || !document["nests"].is_object()) return;
        const std::time_t now = std::time(nullptr);
        for (const auto& entry : document["nests"].items()) {
            if (!entry.value().is_number()) continue;
            const auto id = std::strtol(entry.key().c_str(), nullptr, 10);
            if (id <= 0) continue;
            const auto collectedAt =
                static_cast<std::time_t>(entry.value().get<long long>());
            if (CollectionExpired(collectedAt, now)) continue;
            auto& state = c.nestStates_[static_cast<std::int32_t>(id)];
            state.collected = true;
            state.collectedAt = collectedAt;
        }
        if (!c.nestStates_.empty() && c.core && c.core->log) {
            std::string ids;
            for (const auto& entry : c.nestStates_) {
                if (ids.size() < 160) ids += " " + std::to_string(entry.first);
            }
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO,
                        StringView("Kibo Egg Markers: nest state loaded count=" +
                                   std::to_string(c.nestStates_.size()) + " ids" + ids));
        }
    } catch (...) {
    }
}

bool UpdateNestCollection(ContextData& c, const Context& runtime) {
    if (c.eggs_.empty()) return false;
    const std::time_t now = std::time(nullptr);
    const auto player = ReadPlayer(c.player);
    const bool havePlayer =
        (player.flags & CABBIRD_UNITY_PLAYER_V1_VALID) != 0 && player.entity_id != 0;
    bool changed = false;
    // A taken nest egg disappears from the client item table, so a fixed nest id
    // that is no longer listed is a real collection - but only trust it while
    // the player stands next to the create position, otherwise a freshly loaded
    // world with an empty table would mark every nest collected.
    Object* manager{};
    InvokeObject(runtime, MethodAt(c, Call::MapManager), nullptr, nullptr, manager);
    for (const auto& nestRef : kNestEggs) {
        if (nestRef.world != static_cast<std::int32_t>(c.worldId_)) continue;
        auto& state = c.nestStates_[nestRef.id];
        if (state.collected && CollectionExpired(state.collectedAt, now)) {
            state.collected = false;
            state.collectedAt = 0;
            changed = true;
            if (c.core && c.core->log)
                c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO,
                            StringView("Kibo Egg Markers: nest refreshed id=" +
                                       std::to_string(nestRef.id)));
        }
        bool listed{};
        for (const auto& marker : c.eggs_) {
            if (marker.nest && marker.id == nestRef.id) {
                listed = true;
                break;
            }
        }
        // Walking within three metres of the nest means the egg there was
        // taken (or is being taken right now): hide the marker for the day.
        if (!state.collected && listed && havePlayer) {
            for (const auto& marker : c.eggs_) {
                if (!marker.nest || marker.id != nestRef.id) continue;
                const double dx = player.position[0] - marker.position[0];
                const double dy = player.position[1] - marker.position[1];
                const double dz = player.position[2] - marker.position[2];
                const double horizontal = std::sqrt(dx * dx + dz * dz);
                if (horizontal <= 3.0 && std::abs(dy) <= 2.0) {
                    state.collected = true;
                    state.collectedAt = now;
                    changed = true;
                    if (c.core && c.core->log)
                        c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO,
                                    StringView("Kibo Egg Markers: nest collected id=" +
                                               std::to_string(nestRef.id) + " dist=" +
                                               std::to_string(static_cast<int>(horizontal * 100)) +
                                               "cm"));
                }
                break;
            }
        }
        if (!state.collected && !listed && havePlayer && manager) {
            Vec3 position{};
            bool created{};
            std::int32_t id = nestRef.id;
            void* createArgs[]{&id, &position};
            if (Value(runtime, MethodAt(c, Call::CreatePosition), manager, createArgs,
                      created) &&
                created) {
                const double dx = player.position[0] - position.x;
                const double dy = player.position[1] - position.y;
                const double dz = player.position[2] - position.z;
                const double horizontal = std::sqrt(dx * dx + dz * dz);
                if (horizontal <= 3.0 && std::abs(dy) <= 2.0) {
                    state.collected = true;
                    state.collectedAt = now;
                    changed = true;
                    if (c.core && c.core->log)
                        c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO,
                                    StringView("Kibo Egg Markers: nest collected id=" +
                                               std::to_string(nestRef.id) + " dist=" +
                                               std::to_string(static_cast<int>(horizontal * 100)) +
                                               "cm"));
                }
            }
        }
        if (state.collected) {
            for (auto& marker : c.eggs_) {
                if (marker.nest && marker.id == nestRef.id) marker.complete = true;
            }
        }
    }
    if (changed) {
        c.nestStateDirty_ = true;
        SaveNestState(c);
    }
    return changed;
}


bool EggCollected(ContextData& c, const Context& runtime, Object* map, const Marker& marker) {
    // The list is rebuilt by every scan, and the scan also applies the fixed
    // nest-egg rule, so a marker already refreshed as collected ends the
    // transaction even when the server state carries no answer for it.
    if (marker.complete) return true;
    std::int32_t serverState{-99};
    if (ReadServerComplete(c, runtime, map, marker.id, serverState))
        return serverState == c.completeState_;
    return ReadBool(runtime, MethodAt(c, Call::Complete), map, marker.id, marker.complete);
}

const Marker* FindEgg(const ContextData& c, std::int32_t id) {
    for (const auto& marker : c.eggs_) {
        if (marker.id == id) return &marker;
    }
    return nullptr;
}

std::string ActionNameOf(const ContextData& c, const Context& runtime, Object* interaction) {
    Object* action{};
    if (!InvokeObject(runtime, MethodAt(c, Call::InteractAction), interaction, nullptr, action) ||
        !action)
        return {};
    const auto& api = runtime.Functions();
    return runtime.TypeName(api.il2cpp_class_get_type(api.il2cpp_object_get_class(action)));
}

// ---------------------------------------------------------------------------
// Reward page handling
// ---------------------------------------------------------------------------
// The acquisition page opens once the egg is taken and suspends map interaction
// until it is dismissed, so it has to be closed before the next teleport.
constexpr const char* kBlockingPages[] = {"pageGetPetEgg", "pageExplorationRewards",
                                          "pageExplorationReward", "pageCommonReward",
                                          "pageCommonRewardsTip"};


bool GameWindowForeground() {
    HWND foreground = GetForegroundWindow();
    if (!foreground) return false;
    DWORD processId{};
    GetWindowThreadProcessId(foreground, &processId);
    return processId == GetCurrentProcessId();
}

struct GameWindowSearch {
    HWND window{};
    long area{};
};

BOOL CALLBACK GameWindowSearchProc(HWND window, LPARAM parameter) {
    auto* search = reinterpret_cast<GameWindowSearch*>(parameter);
    DWORD processId{};
    GetWindowThreadProcessId(window, &processId);
    if (processId != GetCurrentProcessId() || !IsWindowVisible(window)) return TRUE;
    RECT client{};
    if (!GetClientRect(window, &client)) return TRUE;
    const long area = (client.right - client.left) * (client.bottom - client.top);
    if (area > search->area) {
        search->area = area;
        search->window = window;
    }
    return TRUE;
}

HWND FindGameWindow() {
    GameWindowSearch search{};
    EnumWindows(&GameWindowSearchProc, reinterpret_cast<LPARAM>(&search));
    return search.window;
}

bool PostEscapeKey(HWND window) {
    if (!window) return false;
    return PostMessageW(window, WM_KEYDOWN, VK_ESCAPE, 0) != 0 &&
           PostMessageW(window, WM_KEYUP, VK_ESCAPE, 0) != 0;
}

bool PostCenterClick(HWND window) {
    if (!window) return false;
    RECT client{};
    if (!GetClientRect(window, &client)) return false;
    const LPARAM point =
        MAKELPARAM((client.right - client.left) / 2, (client.bottom - client.top) / 2);
    return PostMessageW(window, WM_MOUSEMOVE, 0, point) != 0 &&
           PostMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, point) != 0 &&
           PostMessageW(window, WM_LBUTTONUP, 0, point) != 0;
}

bool InjectEscapeKey() {
    if (GameWindowForeground()) {
        INPUT inputs[2]{};
        inputs[0].type = INPUT_KEYBOARD;
        inputs[0].ki.wVk = VK_ESCAPE;
        inputs[1].type = INPUT_KEYBOARD;
        inputs[1].ki.wVk = VK_ESCAPE;
        inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;
        if (SendInput(2, inputs, sizeof(INPUT)) == 2) return true;
    }
    // Posting the key message works even when the game is not the foreground
    // window, so an auto run keeps working while the player reads other windows.
    return PostEscapeKey(FindGameWindow());
}

bool InjectCenterClick() {
    if (GameWindowForeground()) {
        HWND foreground = GetForegroundWindow();
        RECT client{};
        if (foreground && GetClientRect(foreground, &client)) {
            POINT point{(client.right - client.left) / 2, (client.bottom - client.top) / 2};
            if (ClientToScreen(foreground, &point)) {
                const int width = GetSystemMetrics(SM_CXVIRTUALSCREEN);
                const int height = GetSystemMetrics(SM_CYVIRTUALSCREEN);
                const int originX = GetSystemMetrics(SM_XVIRTUALSCREEN);
                const int originY = GetSystemMetrics(SM_YVIRTUALSCREEN);
                if (width > 1 && height > 1) {
                    INPUT inputs[3]{};
                    for (auto& input : inputs) input.type = INPUT_MOUSE;
                    inputs[0].mi.dx =
                        static_cast<LONG>((point.x - originX) * 65535.0 / (width - 1));
                    inputs[0].mi.dy =
                        static_cast<LONG>((point.y - originY) * 65535.0 / (height - 1));
                    inputs[0].mi.dwFlags =
                        MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_MOVE | MOUSEEVENTF_VIRTUALDESK;
                    inputs[1].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
                    inputs[2].mi.dwFlags = MOUSEEVENTF_LEFTUP;
                    if (SendInput(3, inputs, sizeof(INPUT)) == 3) return true;
                }
            }
        }
    }
    return PostCenterClick(FindGameWindow());
}



bool PageOpen(ContextData& c, const Context& runtime, const char* name) {
    const auto& api = runtime.Functions();
    if (!api.il2cpp_string_new) return false;
    Object* page = api.il2cpp_string_new(name);
    if (!page) return false;
    Root pageRoot(runtime, page);
    bool open{};
    const auto check = [&](Call call) {
        auto* method = MethodAt(c, call);
        if (!method) return false;
        void* arguments[]{&page};
        return Value(runtime, method, nullptr, arguments, open) && open;
    };
    return check(Call::PageOpening) || check(Call::PageShowed);
}

void ClosePage(ContextData& c, const Context& runtime, const char* name) {
    // One native close, no secondary escape/click calls: a page that is already
    // closing must not receive a second close in the same frame.
    auto* close = MethodAt(c, Call::PageClose);
    const auto& api = runtime.Functions();
    if (!close || !api.il2cpp_string_new) return;
    Object* pageName = api.il2cpp_string_new(name);
    if (!pageName) return;
    Root pageNameRoot(runtime, pageName);
    void* options{};
    void* callback{};
    bool immediate{};
    void* arguments[]{&pageName, &options, &callback, &immediate};
    Object* ignored{};
    static_cast<void>(runtime.Invoke(close, nullptr, arguments, &ignored));
}

// Locates the acquisition page through the page stack itself and dismisses it
// with the same system escape path as pressing ESC. The page class is matched
// independently of the page-id string so a renamed shipped UI still works.
// Returns true when a reward/acquisition page was found.
void LoadUiGroups(ContextData& c, const Context& runtime) {
    c.uiGroupsLoaded_ = true;
    HMODULE game = GetModuleHandleW(L"GameAssembly.dll");
    auto getFields = game ? reinterpret_cast<ClassGetFields>(
                                GetProcAddress(game, "il2cpp_class_get_fields"))
                          : nullptr;
    auto fieldName = game ? reinterpret_cast<FieldGetName>(
                                GetProcAddress(game, "il2cpp_field_get_name"))
                          : nullptr;
    auto* type = runtime.FindClassAnyImage("Azur.Gameplay", "EUIGroup");
    const auto& api = runtime.Functions();
    if (type && getFields && fieldName) {
        void* iterator{};
        while (auto* field = getFields(type, &iterator)) {
            if ((api.il2cpp_field_get_flags(field) & 0x40u) == 0) continue;
            std::int32_t value{};
            api.il2cpp_field_static_get_value(field, &value);
            if (std::find(c.uiGroups_.begin(), c.uiGroups_.end(), value) == c.uiGroups_.end())
                c.uiGroups_.push_back(value);
            if (c.uiGroups_.size() >= 64) break;
        }
    }
    if (c.uiGroups_.empty()) {
        for (std::int32_t index = 0; index < 16; ++index) c.uiGroups_.push_back(index);
    }
}

bool CloseRewardPages(ContextData& c, const Context& runtime) {
    bool detected{};
    for (const auto* name : kBlockingPages) {
        if (!PageOpen(c, runtime, name)) continue;
        detected = true;
        ClosePage(c, runtime, name);
    }
    auto* top = MethodAt(c, Call::PageTop);
    if (!top) return detected;
    if (!c.uiGroupsLoaded_) LoadUiGroups(c, runtime);
    const auto& api = runtime.Functions();
    for (const auto group : c.uiGroups_) {
        std::int32_t value = group;
        void* arguments[]{&value};
        Object* page{};
        if (!runtime.Invoke(top, nullptr, arguments, &page) || !page) continue;
        Root pageRoot(runtime, page);
        auto* pageClass = api.il2cpp_object_get_class(page);
        std::string className = runtime.TypeName(api.il2cpp_class_get_type(pageClass));
        std::string pageName;
        if (auto* getName = MemberMethod(runtime, page, "get_name", {})) {
            Object* nameObject{};
            if (runtime.Invoke(getName, page, nullptr, &nameObject) && nameObject) {
                if (const auto text = runtime.ReadString(nameObject, 128)) pageName = *text;
            }
        }
        std::string lower(pageName);
        for (char& ch : lower)
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        const bool reward = className.find("ExplorationReward") != std::string::npos ||
                            lower.find("explorationreward") != std::string::npos ||
                            lower.find("getpetegg") != std::string::npos ||
                            lower.find("eggreward") != std::string::npos ||
                            lower.find("rewardpage") != std::string::npos;
        if (!reward) continue;
        detected = true;
        if (auto* esc = MethodAt(c, Call::PageSystemEsc)) {
            bool handled{};
            void* escArguments[]{&page};
            static_cast<void>(Value(runtime, esc, nullptr, escArguments, handled));
        }
        if (auto* gamepad = MemberMethod(runtime, page, "GamepadEsc", {})) {
            Object* ignored{};
            static_cast<void>(runtime.Invoke(gamepad, page, nullptr, &ignored));
        }
        if (auto* onEsc = MemberMethod(runtime, page, "OnEsc", {})) {
            Object* ignored{};
            static_cast<void>(runtime.Invoke(onEsc, page, nullptr, &ignored));
        }
    }
    return detected;
}


// The "obtained" display is the game's common acquisition cut-in
// (Lens.Gameplay.UI.pageCommonCutIn), not a UIManager page. It closes through
// its own instance entry, with the manager tag/name route as bookkeeping.
void LogCollect(ContextData& c, std::uint32_t level, const std::string& message);

std::string CutinOptionsText(ContextData& c, const Context& runtime) {
    auto* manager = runtime.FindClassAnyImage("Azur.Gameplay.UI", "UIManager");
    auto* field = manager ? runtime.FindField(manager, "cutinOptions") : nullptr;
    if (!field) return "cutinOptions=missing";
    const auto& api = runtime.Functions();
    Object* options{};
    api.il2cpp_field_static_get_value(field, &options);
    if (!options) return "cutinOptions=empty";
    Root optionsRoot(runtime, options);
    auto* type = api.il2cpp_object_get_class(options);
    const auto read = [&](const char* name) -> std::string {
        auto* instanceField = runtime.FindField(type, name);
        if (!instanceField) return "?";
        const auto fieldType = runtime.TypeName(api.il2cpp_field_get_type(instanceField));
        if (fieldType == "System.String") {
            Object* value{};
            api.il2cpp_field_get_value(options, instanceField, &value);
            std::string text;
            if (value) {
                if (const auto readText = runtime.ReadString(value, 96)) text = *readText;
            }
            return text;
        }
        if (fieldType == "System.Boolean") {
            bool value{};
            api.il2cpp_field_get_value(options, instanceField, &value);
            return value ? "1" : "0";
        }
        std::int32_t value{};
        api.il2cpp_field_get_value(options, instanceField, &value);
        return std::to_string(value);
    };
    return "name=" + read("name") + " type=" + read("type") + " tag=" + read("tag") +
           " autoClose=" + read("autoClose");
}

void LogCutinDiagnostics(ContextData& c, const Context& runtime) {
    const auto& api = runtime.Functions();
    auto* cutinClass = runtime.FindClassAnyImage("Lens.Gameplay.UI", "pageCommonCutIn");
    std::string parents;
    for (auto* klass = cutinClass; klass && parents.size() < 220;
         klass = api.il2cpp_class_get_parent(klass)) {
        parents += runtime.TypeName(api.il2cpp_class_get_type(klass));
        parents += "<-";
    }
    std::string counts;
    if (cutinClass && api.il2cpp_type_get_object) {
        Object* typeObject = api.il2cpp_type_get_object(api.il2cpp_class_get_type(cutinClass));
        if (typeObject) {
            Root typeRoot(runtime, typeObject);
            for (const auto call : {Call::FindCutin, Call::FindCutins, Call::FindAllCutins}) {
                auto* method = MethodAt(c, call);
                if (!method) {
                    counts += " method?";
                    continue;
                }
                void* arguments[]{&typeObject};
                Object* result{};
                const bool called = runtime.Invoke(method, nullptr, arguments, &result);
                if (!called) {
                    counts += " invoke0";
                } else if (!result) {
                    counts += " none";
                } else {
                    Root resultRoot(runtime, result);
                    if (call == Call::FindCutin) {
                        counts += " one";
                    } else {
                        counts += " n=" + std::to_string(api.il2cpp_array_length(result));
                    }
                }
            }
        }
    }
    std::string isCutin = "?";
    if (cutinClass) {
        if (auto* method = runtime.FindMethodBySignature(cutinClass, "IsCutin", {})) {
            bool value{};
            if (Value(runtime, method, nullptr, nullptr, value)) isCutin = value ? "1" : "0";
        }
    }
    LogCollect(c, CABBIRD_CORE_LOG_LEVEL_V1_INFO,
               "Kibo Egg Markers: cutin diag [" + CutinOptionsText(c, runtime) + "] states=" +
                   counts + " IsCutin=" + isCutin + " parents=" + parents);
}

void CloseRewardCutinManager(ContextData& c, const Context& runtime) {
    const auto& api = runtime.Functions();
    std::int32_t tag = 2;
    std::string name = "pageCommonCutIn";
    if (auto* manager = runtime.FindClassAnyImage("Azur.Gameplay.UI", "UIManager")) {
        if (auto* field = runtime.FindField(manager, "cutinOptions")) {
            Object* options{};
            api.il2cpp_field_static_get_value(field, &options);
            if (options) {
                Root optionsRoot(runtime, options);
                auto* optionType = api.il2cpp_object_get_class(options);
                const auto readInt = [&](const char* fieldName, std::int32_t& output) {
                    auto* instanceField = runtime.FindField(optionType, fieldName);
                    if (!instanceField) return;
                    if (runtime.TypeName(api.il2cpp_field_get_type(instanceField)) !=
                        "System.Int32")
                        return;
                    api.il2cpp_field_get_value(options, instanceField, &output);
                };
                readInt("tag", tag);
                if (auto* nameField = runtime.FindField(optionType, "name")) {
                    if (runtime.TypeName(api.il2cpp_field_get_type(nameField)) == "System.String") {
                        Object* value{};
                        api.il2cpp_field_get_value(options, nameField, &value);
                        if (value) {
                            if (const auto text = runtime.ReadString(value, 96)) name = *text;
                        }
                    }
                }
            }
        }
    }
    if (auto* closeTag = MethodAt(c, Call::CutinCloseTag)) {
        std::int32_t local = tag;
        void* arguments[]{&local};
        Object* ignored{};
        static_cast<void>(runtime.Invoke(closeTag, nullptr, arguments, &ignored));
    }
    if (auto* closeName = MethodAt(c, Call::CutinCloseName)) {
        Object* nameObject =
            api.il2cpp_string_new ? api.il2cpp_string_new(name.c_str()) : nullptr;
        if (nameObject) {
            Root nameRoot(runtime, nameObject);
            void* arguments[]{&nameObject};
            Object* ignored{};
            static_cast<void>(runtime.Invoke(closeName, nullptr, arguments, &ignored));
        }
    }
}
bool CloseRewardCutin(ContextData& c, const Context& runtime) {
    const auto& api = runtime.Functions();
    auto* cutinClass = runtime.FindClassAnyImage("Lens.Gameplay.UI", "pageCommonCutIn");
    if (!cutinClass || !api.il2cpp_type_get_object) return false;
    Object* typeObject = api.il2cpp_type_get_object(api.il2cpp_class_get_type(cutinClass));
    if (!typeObject) return false;
    Root typeRoot(runtime, typeObject);
    Object* instance{};
    if (auto* find = MethodAt(c, Call::FindCutin)) {
        void* arguments[]{&typeObject};
        static_cast<void>(runtime.Invoke(find, nullptr, arguments, &instance));
    }
    if (!instance) {
        for (const auto call : {Call::FindCutins, Call::FindAllCutins}) {
            auto* method = MethodAt(c, call);
            if (!method) continue;
            void* arguments[]{&typeObject};
            Object* array{};
            if (!runtime.Invoke(method, nullptr, arguments, &array) || !array) continue;
            Root arrayRoot(runtime, array);
            const auto length = api.il2cpp_array_length(array);
            for (std::uint32_t index = 0; index < length && index < 64; ++index) {
                Object* element{};
                if (!runtime.ArrayReferenceAt(array, index, &element) || !element) continue;
                instance = element;
                break;
            }
            if (instance) break;
        }
    }
    if (!instance) return false;
    Root instanceRoot(runtime, instance);
    if (auto* close = MemberMethod(runtime, instance, "CloseCutin", {})) {
        Object* ignored{};
        static_cast<void>(runtime.Invoke(close, instance, nullptr, &ignored));
    }
    CloseRewardCutinManager(c, runtime);
    return true;
}


// ---------------------------------------------------------------------------
// Native interaction registry
// ---------------------------------------------------------------------------
struct InteractMatch {
    std::int32_t sid{};
    Vec3 position{};
    bool canTrigger{};
    std::string action;
};

// Maps a map-object id to the native interaction entry the game's prompt button
// drives. The host entity id is authoritative; the world position is a fallback
// for interaction objects that carry a unit id instead of the map id.
bool FindInteract(ContextData& c, const Context& runtime, std::int32_t eggId,
                  const Vec3& eggPosition, InteractMatch& match) {
    match = {};
    if (!c.interactField_) return false;
    Object* manager{};
    if (!InvokeObject(runtime, MethodAt(c, Call::InteractManager), nullptr, nullptr, manager) ||
        !manager)
        return false;
    Root managerRoot(runtime, manager);
    const auto& api = runtime.Functions();
    Object* dictionary{};
    api.il2cpp_field_get_value(manager, c.interactField_, &dictionary);
    if (!dictionary) return false;
    Root dictionaryRoot(runtime, dictionary);
    auto* dictionaryType = api.il2cpp_object_get_class(dictionary);
    auto* valuesMethod = runtime.FindMethodBySignature(dictionaryType, "get_Values", {});
    Object* values{};
    if (!valuesMethod || !runtime.Invoke(valuesMethod, dictionary, nullptr, &values) || !values)
        return false;
    Root valuesRoot(runtime, values);
    auto* valuesType = api.il2cpp_object_get_class(values);
    auto* enumerate = runtime.FindMethodBySignature(valuesType, "GetEnumerator", {});
    Object* enumerator{};
    if (!enumerate || !runtime.Invoke(enumerate, values, nullptr, &enumerator) || !enumerator)
        return false;
    Root enumeratorRoot(runtime, enumerator);
    auto* enumeratorType = api.il2cpp_object_get_class(enumerator);
    auto* moveNext = runtime.FindMethodBySignature(enumeratorType, "MoveNext", {});
    auto* current = runtime.FindMethodBySignature(enumeratorType, "get_Current", {});
    if (!moveNext || !current) return false;
    struct Candidate {
        std::int32_t sid{};
        Vec3 position{};
        bool canTrigger{};
        bool guidMatch{};
        bool actionMatch{};
        double squared{};
        std::string action;
    };
    // An egg entity may host more than one interaction entry. The one the game
    // currently offers is the one whose readiness flag is true, so readiness is
    // ranked above a plain GUID match.
    constexpr int kMaxCandidates = 8;
    Candidate candidates[kMaxCandidates]{};
    int count{};
    const double fallbackSquared = 2.5 * 2.5;
    for (int row = 0; row < 4096; ++row) {
        bool more{};
        if (!StructBool(runtime, moveNext, enumerator, more) || !more) break;
        Object* interaction{};
        if (!StructObject(runtime, current, enumerator, interaction) || !interaction) continue;
        Root interactionRoot(runtime, interaction);
        bool enabled{};
        if (!Value(runtime, MethodAt(c, Call::InteractEnabled), interaction, nullptr, enabled) ||
            !enabled)
            continue;
        std::int32_t sid{};
        if (!Value(runtime, MethodAt(c, Call::InteractSid), interaction, nullptr, sid) || sid <= 0)
            continue;
        Vec3 position{};
        if (!Value(runtime, MethodAt(c, Call::InteractPosition), interaction, nullptr, position))
            continue;
        bool canTrigger{};
        static_cast<void>(
            Value(runtime, MethodAt(c, Call::InteractCanTrigger), interaction, nullptr, canTrigger));
        bool guidMatch{};
        Object* host{};
        Object* entity{};
        if (InvokeObject(runtime, MethodAt(c, Call::InteractHost), interaction, nullptr, host) &&
            host) {
            Root hostRoot(runtime, host);
            if (InvokeObject(runtime, MethodAt(c, Call::InteractEntity), host, nullptr, entity) &&
                entity) {
                Root entityRoot(runtime, entity);
                std::int32_t guid{};
                if (Value(runtime, MethodAt(c, Call::InteractGuid), entity, nullptr, guid) &&
                    guid == eggId)
                    guidMatch = true;
            }
        }
        const auto action = ActionNameOf(c, runtime, interaction);
        const bool actionMatch = action.find("Collection") != std::string::npos ||
                                 action.find("Pickup") != std::string::npos ||
                                 action.find("Egg") != std::string::npos;
        const double dx = static_cast<double>(position.x) - eggPosition.x;
        const double dy = static_cast<double>(position.y) - eggPosition.y;
        const double dz = static_cast<double>(position.z) - eggPosition.z;
        const double squared = dx * dx + dy * dy + dz * dz;
        if (!guidMatch && !(actionMatch && squared <= fallbackSquared)) continue;
        Candidate candidate{sid, position, canTrigger, guidMatch, actionMatch, squared, action};
        const auto score = [](const Candidate& value) {
            double result = 0.0;
            // The egg pickup action must win over other actions the same entity
            // hosts (for example a guide trigger that is already usable).
            if (value.actionMatch) result += 8.0;
            if (value.guidMatch) result += 4.0;
            if (value.canTrigger) result += 2.0;
            result -= value.squared * 0.05;
            return result;
        };
        int worst = -1;
        if (count < kMaxCandidates) {
            worst = count;
            candidates[count++] = candidate;
        } else {
            double worstScore = 1e18;
            for (int index = 0; index < count; ++index) {
                const auto value = score(candidates[index]);
                if (value < worstScore) {
                    worstScore = value;
                    worst = index;
                }
            }
            if (worst >= 0 && score(candidate) > worstScore) candidates[worst] = candidate;
            else continue;
        }
    }
    int best = -1;
    double bestScore = -1e18;
    for (int index = 0; index < count; ++index) {
        const auto value = (candidates[index].actionMatch ? 8.0 : 0.0) +
                           (candidates[index].guidMatch ? 4.0 : 0.0) +
                           (candidates[index].canTrigger ? 2.0 : 0.0) -
                           candidates[index].squared * 0.05;
        if (value > bestScore) {
            bestScore = value;
            best = index;
        }
    }
    if (best < 0) return false;
    match.sid = candidates[best].sid;
    match.position = candidates[best].position;
    match.canTrigger = candidates[best].canTrigger;
    match.action = candidates[best].action;
    return true;
}


// The manager entry refreshes the native readiness check and runs the same
// action invoker as the on-screen button; it never synthesises keyboard input.
bool TriggerInteraction(const ContextData& c, const Context& runtime, std::int32_t sid) {
    const auto* method = MethodAt(c, Call::InteractTrigger);
    if (!method || sid <= 0) return false;
    Object* manager{};
    if (!InvokeObject(runtime, MethodAt(c, Call::InteractManager), nullptr, nullptr, manager) ||
        !manager)
        return false;
    Root managerRoot(runtime, manager);
    std::int32_t value = sid;
    void* arguments[]{&value};
    bool accepted{};
    return Value(runtime, method, manager, arguments, accepted) && accepted;
}

std::int32_t ClickReason(ContextData& c, const Context& runtime) {
    if (c.collectClickReason_ >= 0) return c.collectClickReason_;
    const auto& api = runtime.Functions();
    const auto* click = MethodAt(c, Call::InteractClick);
    const auto* parse = MethodAt(c, Call::EnumParse);
    if (!click || !parse || !api.il2cpp_type_get_object || !api.il2cpp_string_new) return -1;
    Object* type = api.il2cpp_type_get_object(api.il2cpp_method_get_param(click, 0));
    Object* name = api.il2cpp_string_new("BtnClick");
    if (!type || !name) return -1;
    Root typeRoot(runtime, type);
    Root nameRoot(runtime, name);
    void* arguments[]{&type, &name};
    std::int32_t reason{};
    if (!Value(runtime, parse, nullptr, arguments, reason)) return -1;
    c.collectClickReason_ = reason;
    return reason;
}

bool DirectTrigger(ContextData& c, const Context& runtime, Object* interaction) {
    const auto* click = MethodAt(c, Call::InteractClick);
    const auto reason = ClickReason(c, runtime);
    if (!click || !interaction || reason < 0) return false;
    std::int32_t value = reason;
    void* arguments[]{&value};
    Object* ignored{};
    return runtime.Invoke(click, interaction, arguments, &ignored);
}

bool DirectTriggerForSid(ContextData& c, const Context& runtime, std::int32_t sid) {
    if (sid <= 0 || !c.interactField_) return false;
    Object* manager{};
    if (!InvokeObject(runtime, MethodAt(c, Call::InteractManager), nullptr, nullptr, manager) ||
        !manager)
        return false;
    Root managerRoot(runtime, manager);
    const auto& api = runtime.Functions();
    Object* dictionary{};
    api.il2cpp_field_get_value(manager, c.interactField_, &dictionary);
    if (!dictionary) return false;
    Root dictionaryRoot(runtime, dictionary);
    auto* dictionaryType = api.il2cpp_object_get_class(dictionary);
    auto* valuesMethod = runtime.FindMethodBySignature(dictionaryType, "get_Values", {});
    Object* values{};
    if (!valuesMethod || !runtime.Invoke(valuesMethod, dictionary, nullptr, &values) || !values)
        return false;
    Root valuesRoot(runtime, values);
    auto* valuesType = api.il2cpp_object_get_class(values);
    auto* enumerate = runtime.FindMethodBySignature(valuesType, "GetEnumerator", {});
    Object* enumerator{};
    if (!enumerate || !runtime.Invoke(enumerate, values, nullptr, &enumerator) || !enumerator)
        return false;
    Root enumeratorRoot(runtime, enumerator);
    auto* enumeratorType = api.il2cpp_object_get_class(enumerator);
    auto* moveNext = runtime.FindMethodBySignature(enumeratorType, "MoveNext", {});
    auto* current = runtime.FindMethodBySignature(enumeratorType, "get_Current", {});
    if (!moveNext || !current) return false;
    for (int row = 0; row < 4096; ++row) {
        bool more{};
        if (!StructBool(runtime, moveNext, enumerator, more) || !more) break;
        Object* interaction{};
        if (!StructObject(runtime, current, enumerator, interaction) || !interaction) continue;
        Root interactionRoot(runtime, interaction);
        std::int32_t candidate{};
        if (!Value(runtime, MethodAt(c, Call::InteractSid), interaction, nullptr, candidate) ||
            candidate != sid)
            continue;
        return DirectTrigger(c, runtime, interaction);
    }
    return false;
}

// ---------------------------------------------------------------------------
// Player positioning helpers
// ---------------------------------------------------------------------------
void ReleasePlayerHold(ContextData& c) {
    if (!c.motion || !c.motion->release || !c.holdHandle_.id) return;
    static_cast<void>(c.motion->release(c.motion->user, c.holdHandle_));
    c.holdHandle_ = {};
}

bool AcquirePlayerHold(ContextData& c, std::uint64_t entity) {
    if (!c.motion || !c.motion->acquire || entity == 0) return false;
    if (c.holdHandle_.id) return true;
    CabbirdUnityPlayerMotionRequestV1 request{sizeof(request)};
    request.mode = CABBIRD_UNITY_PLAYER_MOTION_V1_HOLD_POSITION;
    request.entity_id = entity;
    if (!Succeeded(c.motion->acquire(c.motion->user, &request, &c.holdHandle_))) {
        c.holdHandle_ = {};
        return false;
    }
    return true;
}

bool PlayerPosition(ContextData& c, double out[3]) {
    const auto player = ReadPlayer(c.player);
    if (!PlayerValid(player)) return false;
    std::copy(std::begin(player.position), std::end(player.position), out);
    return true;
}

bool RequestTeleportTo(ContextData& c, const Context& runtime, const double target[3]) {
    if (!c.teleport || !c.teleport->teleport || !c.teleport->state) return false;
    ReleasePlayerHold(c);
    const auto player = ReadPlayer(c.player);
    if (!PlayerValid(player)) return false;
    CabbirdUnityPlayerWriteResultV1 previous{sizeof(previous)};
    c.collectSequence_ = Succeeded(c.teleport->state(c.teleport->user, &previous))
                             ? previous.request_sequence
                             : 0;
    CabbirdUnityPlayerWriteRequestV1 request{sizeof(request)};
    request.entity_id = player.entity_id;
    // Face the destination in the same write: the native interaction prompt is
    // only offered while the controlled character looks towards the target.
    const double dx = target[0] - player.position[0];
    const double dz = target[2] - player.position[2];
    if (std::abs(dx) > 1e-4 || std::abs(dz) > 1e-4) {
        constexpr double kRadiansToDegrees = 57.29577951308232;
        request.flags = CABBIRD_UNITY_PLAYER_WRITE_V1_SET_ROTATION;
        request.euler_degrees[0] = 0.0;
        request.euler_degrees[1] = std::atan2(dx, dz) * kRadiansToDegrees;
        request.euler_degrees[2] = 0.0;
    } else {
        request.flags = CABBIRD_UNITY_PLAYER_WRITE_V1_NONE;
    }
    std::copy(target, target + 3, request.position);
    c.collectEntity_ = player.entity_id;
    return Succeeded(c.teleport->teleport(c.teleport->user, &request));
}

bool RotateTowards(ContextData& c, const Context& runtime, const double target[3]) {
    if (!c.teleport || !c.teleport->teleport || !c.teleport->state) return false;
    const auto player = ReadPlayer(c.player);
    if (!PlayerValid(player)) return false;
    CabbirdUnityPlayerWriteResultV1 previous{sizeof(previous)};
    c.collectSequence_ = Succeeded(c.teleport->state(c.teleport->user, &previous))
                             ? previous.request_sequence
                             : 0;
    CabbirdUnityPlayerWriteRequestV1 request{sizeof(request)};
    request.entity_id = player.entity_id;
    const double dx = target[0] - player.position[0];
    const double dz = target[2] - player.position[2];
    if (std::abs(dx) <= 1e-4 && std::abs(dz) <= 1e-4) return false;
    constexpr double kRadiansToDegrees = 57.29577951308232;
    // Same position, new heading: a standing rotate cannot be reverted by the
    // movement controller the way a landing snap can.
    request.flags = CABBIRD_UNITY_PLAYER_WRITE_V1_SET_ROTATION;
    request.euler_degrees[0] = 0.0;
    request.euler_degrees[1] = std::atan2(dx, dz) * kRadiansToDegrees;
    request.euler_degrees[2] = 0.0;
    std::copy(player.position, player.position + 3, request.position);
    c.collectEntity_ = player.entity_id;
    return Succeeded(c.teleport->teleport(c.teleport->user, &request));
}
// A large transform write is routinely corrected by the game. Several short,
// verified hops converge on the interaction anchor instead.
bool StepToward(ContextData& c, const Context& runtime, const double destination[3]) {
    double player[3]{};
    if (!PlayerPosition(c, player)) return false;
    const double direction[3]{destination[0] - player[0], destination[1] - player[1],
                              destination[2] - player[2]};
    const double distance =
        std::sqrt(direction[0] * direction[0] + direction[1] * direction[1] +
                  direction[2] * direction[2]);
    if (!std::isfinite(distance)) return false;
    double target[3]{};
    if (distance > 1e-3) {
        // Short hops keep the game from correcting the transform. Near the target
        // the hop also stops short so it never overshoots the interaction anchor
        // and lands past a roof edge.
        const double step = distance <= 3.0 ? std::min(1.2, std::max(0.35, distance - 0.3))
                                            : std::min(2.0, distance);
        const double ratio = step / distance;
        for (int axis = 0; axis < 3; ++axis)
            target[axis] = player[axis] + direction[axis] * ratio;
        // Only the final hop should use the anchor height; long hops keep the
        // current altitude so the character is not dropped through a slope.
        if (distance > 3.0) target[1] = player[1] + direction[1] * ratio;
    } else {
        std::copy(destination, destination + 3, target);
    }
    return RequestTeleportTo(c, runtime, target);
}

// ---------------------------------------------------------------------------
// Automatic collection transaction
// ---------------------------------------------------------------------------
void LogCollect(ContextData& c, std::uint32_t level, const std::string& message) {
    if (!c.core || !c.core->log) return;
    c.core->log(c.core->user, level, StringView(message));
}

bool CollectRunning(CollectPhase phase) {
    return phase == CollectPhase::Preparing || phase == CollectPhase::Teleporting ||
           phase == CollectPhase::Approaching || phase == CollectPhase::Interacting ||
           phase == CollectPhase::Closing || phase == CollectPhase::WaitingNew;
}

void SetCollectPhase(ContextData& c, CollectPhase phase) {
    c.collectPhase_ = phase;
    c.collectPhaseUi_.store(static_cast<int>(phase));
    c.collectActiveUi_.store(CollectRunning(phase));
}

void SetCollectDeadline(ContextData& c, int seconds) {
    c.collectDeadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
}

void FinishRun(ContextData& c, CollectPhase phase, const std::string& detail) {
    ReleasePlayerHold(c);
    SetCollectPhase(c, phase);
    c.collectTarget_ = 0;
    c.collectPending_ = 0;
    std::string message = "Kibo Egg Markers: collect run stopped done=" +
                          std::to_string(c.collectCompleted_) + " skipped=" +
                          std::to_string(c.collectSkipped_);
    if (!detail.empty()) message += " detail=" + detail;
    LogCollect(c, phase == CollectPhase::Failed ? CABBIRD_CORE_LOG_LEVEL_V1_WARNING
                                                : CABBIRD_CORE_LOG_LEVEL_V1_INFO,
               message);
}

void FailTarget(ContextData& c, const std::string& detail) {
    ReleasePlayerHold(c);
    ++c.collectSkipped_;
    ++c.collectConsecutiveFailures_;
    if (c.collectTarget_ > 0) c.collectDone_.insert(c.collectTarget_);
    LogCollect(c, CABBIRD_CORE_LOG_LEVEL_V1_WARNING,
               "Kibo Egg Markers: collect skip id=" + std::to_string(c.collectTarget_) +
                   " detail=" + detail);
    // Never give up early while other eggs can still be collected: every id is
    // attempted at most once, so the queue itself is the stop condition. Only a
    // run that has not collected anything after several skips is broken.
    if (!c.collectAll_ || (c.collectSkipped_ >= 8 && c.collectCompleted_ == 0)) {
        FinishRun(c, CollectPhase::Failed, "no target could be collected");
        return;
    }
    c.collectTarget_ = 0;
    c.collectApproach_ = 0;
    SetCollectPhase(c, CollectPhase::Preparing);
    c.collectNext_ = {};
}

void CompleteTarget(ContextData& c) {
    ReleasePlayerHold(c);
    ++c.collectCompleted_;
    c.collectConsecutiveFailures_ = 0;
    if (c.collectTarget_ > 0) c.collectDone_.insert(c.collectTarget_);
    LogCollect(c, CABBIRD_CORE_LOG_LEVEL_V1_INFO,
               "Kibo Egg Markers: collect done id=" + std::to_string(c.collectTarget_));
    c.rescan.store(true);
    c.collectTarget_ = 0;
    c.collectApproach_ = 0;
    if (!c.collectAll_) {
        FinishRun(c, CollectPhase::Finished, {});
        return;
    }
    SetCollectPhase(c, CollectPhase::Preparing);
    c.collectNext_ = {};
}

void RetryTeleport(ContextData& c, const Context& runtime, const std::string& reason);

void StartTarget(ContextData& c, const Context& runtime, std::int32_t id) {
    const auto now = std::chrono::steady_clock::now();
    c.collectTarget_ = id;
    c.collectTargetUi_.store(id);
    c.collectSid_ = 0;
    c.collectInteractFound_ = false;
    c.collectInteractReady_ = false;
    c.collectAction_.clear();
    c.collectRetries_ = 0;
    c.collectApproach_ = 0;
    c.collectTriggers_ = 0;
    c.collectSequence_ = 0;
    c.collectNext_ = {};
    c.collectFalls_ = 0;
    c.faceAttempts_ = 0;
    c.collectLandingAt_ = {};
    ReleasePlayerHold(c);
    // A target that is not interactable within ten seconds is treated as not
    // present and skipped so the run keeps moving.
    c.collectDeadline_ = now + std::chrono::seconds(10);
    const Marker* marker = FindEgg(c, id);
    if (!marker) {
        FailTarget(c, "target is no longer on the map");
        return;
    }
    if (marker->complete) {
        CompleteTarget(c);
        return;
    }
    if (!marker->active) {
        FailTarget(c, "target is not spawned");
        return;
    }
    // Land on the egg spot itself: roof-eave eggs have very little walkable
    // space around them, so any horizontal offset can be off the surface.
    c.collectDesired_[0] = marker->position[0];
    c.collectDesired_[1] = marker->position[1] + 0.3;
    c.collectDesired_[2] = marker->position[2];
    c.collectEggPoint_[0] = marker->position[0];
    c.collectEggPoint_[1] = marker->position[1] + 0.3;
    c.collectEggPoint_[2] = marker->position[2];
    if (!RequestTeleportTo(c, runtime, c.collectDesired_)) {
        // A queued request from the previous hop can still be in flight; retry
        // with the same bounded policy instead of dropping the egg.
        RetryTeleport(c, runtime, "request rejected");
        return;
    }
    SetCollectPhase(c, CollectPhase::Teleporting);
    LogCollect(c, CABBIRD_CORE_LOG_LEVEL_V1_INFO,
               "Kibo Egg Markers: collect start id=" + std::to_string(id));
}

bool SelectNearest(ContextData& c, std::int32_t& selected) {
    double player[3]{};
    const bool havePlayer = PlayerPosition(c, player);
    double best = std::numeric_limits<double>::max();
    selected = 0;
    for (const auto& marker : c.eggs_) {
        // Nests cannot be taken by the native interaction path; the auto pass
        // visiting one would only produce a false "collected" inference.
        if (marker.nest || marker.complete || !marker.active) continue;
        if (c.collectDone_.count(marker.id)) continue;
        double distance = best;
        if (havePlayer) {
            const double dx = marker.position[0] - player[0];
            const double dy = marker.position[1] - player[1];
            const double dz = marker.position[2] - player[2];
            distance = dx * dx + dy * dy + dz * dz;
        } else if (marker.distance >= 0) {
            distance = static_cast<double>(marker.distance) * marker.distance;
        }
        if (distance < best) {
            best = distance;
            selected = marker.id;
        }
    }
    return selected != 0;
}

void TickPrepare(ContextData& c, const Context& runtime) {
    const auto now = std::chrono::steady_clock::now();
    if (now < c.collectNext_) return;
    c.collectNext_ = now + std::chrono::milliseconds(400);
    if (c.popupReady_.load() && (CloseRewardCutin(c, runtime) ||
                                   CloseRewardPages(c, runtime)))
        return;
    if (c.collectPending_ != 0) {
        const auto id = c.collectPending_;
        c.collectPending_ = 0;
        StartTarget(c, runtime, id);
        return;
    }
    if (!c.collectAll_) {
        FinishRun(c, c.collectSkipped_ > 0 ? CollectPhase::Failed : CollectPhase::Finished, {});
        return;
    }
    std::int32_t id{};
    if (SelectNearest(c, id)) {
        c.collectIdleSince_ = {};
        StartTarget(c, runtime, id);
        return;
    }
    if (c.collectIdleSince_.time_since_epoch().count() == 0) c.collectIdleSince_ = now;
    if (now - c.collectIdleSince_ > std::chrono::seconds(12)) {
        FinishRun(c, CollectPhase::Finished, "no more targets");
        return;
    }
    SetCollectPhase(c, CollectPhase::WaitingNew);
    c.rescan.store(true);
}

void TickWaitingNew(ContextData& c, const Context& runtime) {
    const auto now = std::chrono::steady_clock::now();
    if (now < c.collectNext_) return;
    c.collectNext_ = now + std::chrono::milliseconds(500);
    std::int32_t id{};
    if (SelectNearest(c, id)) {
        c.collectIdleSince_ = {};
        SetCollectPhase(c, CollectPhase::Preparing);
        c.collectNext_ = {};
        return;
    }
    if (now - c.collectIdleSince_ > std::chrono::seconds(12))
        FinishRun(c, CollectPhase::Finished, "no more targets");
}

void RetryTeleport(ContextData& c, const Context& runtime, const std::string& reason) {
    ++c.collectRetries_;
    if (c.collectRetries_ > 10) {
        FailTarget(c, "teleport failed: " + reason);
        return;
    }
    double player[3]{};
    double target[3]{};
    if (PlayerPosition(c, player)) {
        for (int axis = 0; axis < 3; ++axis)
            target[axis] = player[axis] + (c.collectDesired_[axis] - player[axis]) * 0.5;
    } else {
        std::copy(std::begin(c.collectDesired_), std::end(c.collectDesired_), target);
    }
    if (!RequestTeleportTo(c, runtime, target)) {
        FailTarget(c, "teleport request rejected");
        return;
    }
    SetCollectPhase(c, CollectPhase::Teleporting);
}

void TickTeleporting(ContextData& c, const Context& runtime) {
    if (!c.teleport) {
        FailTarget(c, "teleport service unavailable");
        return;
    }
    CabbirdUnityPlayerWriteResultV1 result{sizeof(result)};
    const auto status = c.teleport->state(c.teleport->user, &result);
    if (!Succeeded(status)) {
        if (status.code != CABBIRD_STATUS_V1_NOT_FOUND)
            RetryTeleport(c, runtime, "state status=" + std::to_string(status.code));
        return;
    }
    if (result.request_sequence == c.collectSequence_) return;
    if (result.entity_id != c.collectEntity_) {
        RetryTeleport(c, runtime, "state names another entity");
        return;
    }
    if (result.result_code == CABBIRD_UNITY_PLAYER_WRITE_V1_RESULT_PENDING) return;
    const bool correctedButClose =
        result.result_code == CABBIRD_UNITY_PLAYER_WRITE_V1_RESULT_REFUSED &&
        result.position_error <= 1.0;
    if (result.result_code == CABBIRD_UNITY_PLAYER_WRITE_V1_RESULT_OK || correctedButClose) {
        c.collectApproach_ = 0;
        double measured[3]{};
        if (PlayerPosition(c, measured)) {
            c.collectLandingY_ = measured[1];
            c.collectLandingAt_ = std::chrono::steady_clock::now();
        }
        SetCollectPhase(c, CollectPhase::Approaching);
        c.collectNext_ = {};
        return;
    }
    RetryTeleport(c, runtime, "result=" + std::to_string(result.result_code) + " error=" +
                                  Number(result.position_error, 2));
}

void TickApproach(ContextData& c, const Context& runtime, Object* map) {
    const auto now = std::chrono::steady_clock::now();
    if (now < c.collectNext_) return;
    c.collectNext_ = now + std::chrono::milliseconds(250);
    if (++c.collectApproach_ > 60) {
        FailTarget(c, "target never became interactable");
        return;
    }
    const Marker* marker = FindEgg(c, c.collectTarget_);
    if (!marker) {
        FailTarget(c, "target disappeared");
        return;
    }
    if (EggCollected(c, runtime, map, *marker)) {
        SetCollectPhase(c, CollectPhase::Closing);
        SetCollectDeadline(c, 6);
        c.collectClosingAt_ = now;
        c.collectNext_ = {};
        return;
    }
    double player[3]{};
    if (!PlayerPosition(c, player)) return;
    // A roof-eave landing can slide off the edge; catch the drop and retry the
    // jump instead of waiting out the whole target timeout.
    if (c.collectLandingAt_.time_since_epoch().count() != 0 &&
        now - c.collectLandingAt_ < std::chrono::milliseconds(2000) &&
        player[1] < c.collectLandingY_ - 1.2) {
        c.collectLandingAt_ = {};
        ++c.collectFalls_;
        if (c.collectFalls_ <= 3 && RequestTeleportTo(c, runtime, c.collectEggPoint_)) {
            SetCollectPhase(c, CollectPhase::Teleporting);
            return;
        }
        FailTarget(c, "fell off the ledge");
        return;
    }
    if (marker->nest) {
        // Nest eggs are fixed collectibles taken with the game's own interact
        // action; the client exposes no manager entry for them. Arrive and wait:
        // the marker completes only once the egg actually disappears from the
        // client table while the player stands here.
        const double nestDx = marker->position[0] - player[0];
        const double nestDy = marker->position[1] - player[1];
        const double nestDz = marker->position[2] - player[2];
        const double nestHorizontal = std::sqrt(nestDx * nestDx + nestDz * nestDz);
        if (nestHorizontal <= 3.0 && std::abs(nestDy) <= 2.0) {
            UpdateNestCollection(c, runtime);
            // Waiting for the manual pick-up must not trip the ten second
            // target timeout.
            SetCollectDeadline(c, 30);
            const Marker* refreshed = FindEgg(c, c.collectTarget_);
            if (!refreshed || refreshed->complete) {
                CompleteTarget(c);
            } else {
                c.collectNext_ = now + std::chrono::milliseconds(400);
            }
            return;
        }
        const double nestDistance =
            std::sqrt(nestDx * nestDx + nestDy * nestDy + nestDz * nestDz);
        if (nestDistance > 1.5) {
            if (StepToward(c, runtime, c.collectDesired_)) {
                SetCollectPhase(c, CollectPhase::Teleporting);
            } else {
                FailTarget(c, "teleport toward the nest rejected");
            }
            return;
        }
        c.collectNext_ = now + std::chrono::milliseconds(400);
        return;
    }
    const Vec3 eggPoint{static_cast<float>(marker->position[0]),
                        static_cast<float>(marker->position[1]),
                        static_cast<float>(marker->position[2])};
    InteractMatch match{};
    if (FindInteract(c, runtime, marker->id, eggPoint, match)) {
        if (c.interactLogTarget_ != c.collectTarget_) {
            c.interactLogTarget_ = c.collectTarget_;
            LogCollect(c, CABBIRD_CORE_LOG_LEVEL_V1_INFO,
                       "Kibo Egg Markers: interact id=" + std::to_string(marker->id) +
                           " sid=" + std::to_string(match.sid) + " can=" +
                           (match.canTrigger ? "1" : "0") + " action=" + match.action);
        }
        c.collectInteractFound_ = true;
        c.collectSid_ = match.sid;
        c.collectInteractReady_ = match.canTrigger;
        c.collectAction_ = match.action;
        c.collectInteract_[0] = match.position.x;
        c.collectInteract_[1] = match.position.y + 0.3;
        c.collectInteract_[2] = match.position.z;
        std::copy(std::begin(c.collectInteract_), std::end(c.collectInteract_),
                  c.collectDesired_);
        const double dx = c.collectInteract_[0] - player[0];
        const double dy = c.collectInteract_[1] - player[1];
        const double dz = c.collectInteract_[2] - player[2];
        const double distance = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (!match.canTrigger) {
            // The native readiness flag is gated on facing, and the controller
            // rewrites the heading after a landing snap, so the rotation inside
            // the teleport write is unreliable. Rotate in place (same position,
            // SET_ROTATION) until the manager reports the interaction ready.
            ReleasePlayerHold(c);
            ++c.faceAttempts_;
            if (c.faceAttempts_ > 12) {
                FailTarget(c, "could not face the egg");
                return;
            }
            if (c.collectApproach_ % 3 == 0) {
                if (c.faceAttempts_ == 1 || c.faceAttempts_ % 4 == 0) {
                    LogCollect(c, CABBIRD_CORE_LOG_LEVEL_V1_INFO,
                               "Kibo Egg Markers: face retry id=" +
                                   std::to_string(c.collectTarget_) + " attempts=" +
                                   std::to_string(c.faceAttempts_) + " dist=" +
                                   std::to_string(static_cast<int>(distance)));
                }
                double anchor[3]{c.collectInteract_[0], c.collectInteract_[1],
                                 c.collectInteract_[2]};
                if (RotateTowards(c, runtime, anchor)) {
                    SetCollectPhase(c, CollectPhase::Teleporting);
                    return;
                }
            }
        } else {
            c.faceAttempts_ = 0;
            // Hold the character in place only once the interaction is offered:
            // this keeps roof-eave and slope landings from sliding off without
            // locking the pose while the facing is still being corrected.
            if (distance <= 4.0 && c.holdHandle_.id == 0 &&
                now - c.collectLandingAt_ > std::chrono::milliseconds(400) &&
                std::abs(player[1] - c.collectLandingY_) < 1.0) {
                const auto snapshot = ReadPlayer(c.player);
                if (PlayerValid(snapshot)) AcquirePlayerHold(c, snapshot.entity_id);
            }
        }
        // The manager refreshes the native readiness check itself, so ask it as
        // soon as the anchor is in range; the cached CanTrigger flag lags.
        if (distance <= 3.5 && TriggerInteraction(c, runtime, match.sid)) {
            SetCollectPhase(c, CollectPhase::Interacting);
            SetCollectDeadline(c, 8);
            c.collectTriggers_ = 1;
            c.collectNext_ = now + std::chrono::milliseconds(900);
            return;
        }
        if (distance > 1.6) {
            if (StepToward(c, runtime, c.collectInteract_)) {
                SetCollectPhase(c, CollectPhase::Teleporting);
                return;
            }
            FailTarget(c, "teleport toward the interaction point rejected");
            return;
        }
        // Close enough: the game may still be updating readiness. The raw
        // action event is the last resort when the manager never accepts it.
        if (c.collectApproach_ % 8 == 0 && DirectTriggerForSid(c, runtime, match.sid)) {
            SetCollectPhase(c, CollectPhase::Interacting);
            SetCollectDeadline(c, 8);
            c.collectTriggers_ = 1;
            c.collectNext_ = now + std::chrono::milliseconds(900);
        }
        return;
    }
    // The registry has no entry yet; edge toward the map position until the
    // streamed interaction appears.
    const double dx = c.collectDesired_[0] - player[0];
    const double dy = c.collectDesired_[1] - player[1];
    const double dz = c.collectDesired_[2] - player[2];
    if (std::sqrt(dx * dx + dy * dy + dz * dz) > 2.0) {
        if (StepToward(c, runtime, c.collectDesired_)) {
            SetCollectPhase(c, CollectPhase::Teleporting);
            return;
        }
        FailTarget(c, "teleport toward the target rejected");
    }
}

void TickInteracting(ContextData& c, const Context& runtime, Object* map) {
    const auto now = std::chrono::steady_clock::now();
    const Marker* marker = FindEgg(c, c.collectTarget_);
    const auto closeTarget = [&]() {
        SetCollectPhase(c, CollectPhase::Closing);
        SetCollectDeadline(c, 6);
        c.collectClosingAt_ = now;
        c.collectNext_ = {};
    };
    // A picked-up egg may also leave the map records even when the server
    // completion field lags; after our trigger a missing/despawned target is
    // positive evidence of success.
    if (!marker || EggCollected(c, runtime, map, *marker) ||
        !ReadBool(runtime, MethodAt(c, Call::Active), map, marker->id,
                  marker ? marker->active : false)) {
        closeTarget();
        return;
    }
    if (now < c.collectNext_) return;
    c.collectNext_ = now + std::chrono::milliseconds(900);
    if (++c.collectTriggers_ > 8) {
        FailTarget(c,
                   "interaction did not complete (another auto-interact plugin, e.g. Auto Loot, may hold the native interaction channel)");
        return;
    }
    const Vec3 eggPoint{static_cast<float>(marker->position[0]),
                        static_cast<float>(marker->position[1]),
                        static_cast<float>(marker->position[2])};
    InteractMatch match{};
    if (!FindInteract(c, runtime, marker->id, eggPoint, match)) return;
    c.collectSid_ = match.sid;
    double player[3]{};
    if (PlayerPosition(c, player)) {
        const double dx = match.position.x - player[0];
        const double dy = match.position.y - player[1];
        const double dz = match.position.z - player[2];
        if (std::sqrt(dx * dx + dy * dy + dz * dz) > 4.0) {
            c.collectInteract_[0] = match.position.x;
            c.collectInteract_[1] = match.position.y + 0.3;
            c.collectInteract_[2] = match.position.z;
            if (StepToward(c, runtime, c.collectInteract_)) {
                SetCollectPhase(c, CollectPhase::Teleporting);
                return;
            }
        }
    }
    // The controller can still be overwriting the heading during retries;
    // re-issue a standing rotation before the next trigger attempt.
    if (c.collectTriggers_ % 2 == 0) {
        ReleasePlayerHold(c);
        double anchor[3]{match.position.x, match.position.y, match.position.z};
        static_cast<void>(RotateTowards(c, runtime, anchor));
    }
    const bool accepted = TriggerInteraction(c, runtime, match.sid);
    if (!accepted) {
        // The manager declined the click; the raw action event is the last
        // resort and does not need the cached readiness flag.
        if (c.collectTriggers_ >= 3) static_cast<void>(DirectTriggerForSid(c, runtime, match.sid));
    }
    if (c.collectTriggers_ <= 3 || !accepted) {
        LogCollect(c, CABBIRD_CORE_LOG_LEVEL_V1_INFO,
                   "Kibo Egg Markers: trigger id=" + std::to_string(c.collectTarget_) +
                       " sid=" + std::to_string(match.sid) + " accepted=" +
                       (accepted ? "1" : "0") + " can=" + (match.canTrigger ? "1" : "0") +
                       " action=" + match.action);
    }
}

bool ProbeAndCloseRewardPages(ContextData& c, const Context& runtime) {
    auto* manager = runtime.FindClassAnyImage("Azur.Gameplay.UI", "UIManager");
    if (!manager) return false;
    const auto& api = runtime.Functions();
    bool shown{};
    auto* getAll = runtime.FindMethodBySignature(manager, "GetAllPages",
                                                 {"Azur.Gameplay.EUIGroup"});
    if (!getAll) return false;
    if (!c.uiGroupsLoaded_) LoadUiGroups(c, runtime);
    for (const auto group : c.uiGroups_) {
        std::int32_t value = group;
        void* arguments[]{&value};
        Object* list{};
        if (!runtime.Invoke(getAll, nullptr, arguments, &list) || !list) continue;
        Root listRoot(runtime, list);
        auto* listClass = api.il2cpp_object_get_class(list);
        const auto* countMethod = runtime.FindMethodBySignature(listClass, "get_Count", {});
        const auto* itemMethod = runtime.FindMethodBySignature(listClass, "get_Item",
                                                               {"System.Int32"});
        std::int32_t count{};
        if (!countMethod || !itemMethod ||
            !Value(runtime, countMethod, list, nullptr, count) || count < 0)
            continue;
        for (std::int32_t index = 0; index < count && index < 128; ++index) {
            void* itemArguments[]{&index};
            Object* page{};
            if (!runtime.Invoke(itemMethod, list, itemArguments, &page) || !page) continue;
            Root pageRoot(runtime, page);
            auto* pageClass = api.il2cpp_object_get_class(page);
            std::string className = runtime.TypeName(api.il2cpp_class_get_type(pageClass));
            bool visible{};
            for (const auto* showMethod : {"get_isShowed", "get_bShow"}) {
                if (auto* method = MemberMethod(runtime, page, showMethod, {})) {
                    bool valueShow{};
                    if (Value(runtime, method, page, nullptr, valueShow) && valueShow) {
                        visible = true;
                        break;
                    }
                }
            }
            if (!visible) continue;
            std::string pageName;
            if (auto* getName = MemberMethod(runtime, page, "get_name", {})) {
                Object* nameObject{};
                if (runtime.Invoke(getName, page, nullptr, &nameObject) && nameObject) {
                    if (const auto text = runtime.ReadString(nameObject, 96)) pageName = *text;
                }
            }
            if (pageName.empty()) continue;
            std::string lowerName(pageName);
            for (char& ch : lowerName)
                ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            std::string lowerClass(className);
            for (char& ch : lowerClass)
                ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            const bool reward = lowerName.find("reward") != std::string::npos ||
                                lowerName.find("getpetegg") != std::string::npos ||
                                lowerName.find("obtain") != std::string::npos ||
                                lowerClass.find("reward") != std::string::npos ||
                                lowerClass.find("obtain") != std::string::npos;
            if (!reward) continue;
            shown = true;
            // Dismiss the Lua page the same way the player does: synthetic ESC
            // and a synthetic left click in the centre of the game window. The
            // page-close APIs crashed the client, and this path only sends input
            // while the page is confirmed visible and the game owns the
            // foreground window.
            if (c.closeActionTarget_ != c.collectTarget_ ||
                c.closeActionPage_ != pageName) {
                c.closeActionTarget_ = c.collectTarget_;
                c.closeActionPage_ = pageName;
                c.closeActionAttempts_ = 0;
            }
            if (c.closeActionAttempts_ >= 4) continue;
            ++c.closeActionAttempts_;
            std::string method;
            bool sent{};
            if (c.closeActionAttempts_ == 1 || c.closeActionAttempts_ == 3) {
                method = "key-esc";
                sent = InjectEscapeKey();
            } else {
                method = "mouse-click";
                sent = InjectCenterClick();
            }
            LogCollect(c, CABBIRD_CORE_LOG_LEVEL_V1_INFO,
                       "Kibo Egg Markers: closing reward page " + pageName + " via " +
                           method + (sent ? " sent=1" : " sent=0") + " class=" + className);
        }
    }
    return shown;
}

void TickClosing(ContextData& c, const Context& runtime) {
    const auto now = std::chrono::steady_clock::now();
    // The acquisition display appears a moment after the server completion flag.
    if (now - c.collectClosingAt_ < std::chrono::milliseconds(800)) return;
    if (!c.popupReady_.load() || now >= c.collectDeadline_) {
        CompleteTarget(c);
        return;
    }
    if (now < c.collectNext_) return;
    c.collectNext_ = now + std::chrono::milliseconds(500);
    if (c.cutinDiagTarget_ != c.collectTarget_) {
        c.cutinDiagTarget_ = c.collectTarget_;
        LogCutinDiagnostics(c, runtime);
    }
    const bool detected = ProbeAndCloseRewardPages(c, runtime);
    if (!detected && now - c.collectClosingAt_ > std::chrono::milliseconds(2000))
        CompleteTarget(c);
}


void TickCollect(ContextData& c, const Context& runtime, Object* map) {
    if (!c.pickupReady_.load()) return;
    const auto now = std::chrono::steady_clock::now();
    if (const auto command = c.collectCommand_.exchange(0, std::memory_order_acq_rel);
        command != 0) {
        if (command == -1) {
            if (CollectRunning(c.collectPhase_)) FinishRun(c, CollectPhase::Stopped, "stopped");
            return;
        }
        c.collectAll_ = command == -2;
        c.collectPending_ = command > 0 ? command : 0;
        c.collectDone_.clear();
        c.collectCompleted_ = 0;
        c.collectSkipped_ = 0;
        c.collectConsecutiveFailures_ = 0;
        c.collectTarget_ = 0;
        c.collectApproach_ = 0;
        c.collectIdleSince_ = {};
        c.collectDeadline_ = {};
        c.collectNext_ = {};
        c.collectDoneUi_.store(0);
        c.collectTargetUi_.store(0);
        SetCollectPhase(c, CollectPhase::Preparing);
        LogCollect(c, CABBIRD_CORE_LOG_LEVEL_V1_INFO,
                   command == -2 ? "Kibo Egg Markers: collect all started"
                                 : "Kibo Egg Markers: collect single started id=" +
                                       std::to_string(command));
    }
    if (!CollectRunning(c.collectPhase_)) return;
    if (c.collectDeadline_.time_since_epoch().count() != 0 && now >= c.collectDeadline_ &&
        c.collectPhase_ != CollectPhase::Closing && c.collectPhase_ != CollectPhase::Preparing &&
        c.collectPhase_ != CollectPhase::WaitingNew) {
        FailTarget(c, "timed out stage=" + std::to_string(static_cast<int>(c.collectPhase_)));
        return;
    }
    c.collectDoneUi_.store(static_cast<int>(c.collectCompleted_));
    c.collectActiveUi_.store(true);
    switch (c.collectPhase_) {
        case CollectPhase::Preparing:
            TickPrepare(c, runtime);
            break;
        case CollectPhase::WaitingNew:
            TickWaitingNew(c, runtime);
            break;
        case CollectPhase::Teleporting:
            TickTeleporting(c, runtime);
            break;
        case CollectPhase::Approaching:
            TickApproach(c, runtime, map);
            break;
        case CollectPhase::Interacting:
            TickInteracting(c, runtime, map);
            break;
        case CollectPhase::Closing:
            TickClosing(c, runtime);
            break;
        default:
            break;
    }
}

// The acquisition page that opens after a pick-up suspends the map and must be
// dismissed before the next teleport. The typed page manager is used first, and
// a probe logs enough metadata to diagnose a client where the page name or a


void LogCurrentPages(ContextData& c, const Context& runtime) {
    auto* manager = runtime.FindClassAnyImage("Azur.Gameplay.UI", "UIManager");
    if (!manager) return;
    const auto& api = runtime.Functions();
    if (!c.uiGroupsLoaded_) LoadUiGroups(c, runtime);
    std::string text;
    auto* getAll = runtime.FindMethodBySignature(manager, "GetAllPages",
                                                 {"Azur.Gameplay.EUIGroup"});
    for (const auto group : c.uiGroups_) {
        std::int32_t value = group;
        void* arguments[]{&value};
        Object* list{};
        if (!getAll || !runtime.Invoke(getAll, nullptr, arguments, &list) || !list) {
            text += " g=" + std::to_string(group) + "=fail";
            continue;
        }
        Root listRoot(runtime, list);
        auto* listClass = api.il2cpp_object_get_class(list);
        const auto* countMethod = runtime.FindMethodBySignature(listClass, "get_Count", {});
        const auto* itemMethod = runtime.FindMethodBySignature(listClass, "get_Item",
                                                               {"System.Int32"});
        std::int32_t count{};
        if (!countMethod || !itemMethod ||
            !Value(runtime, countMethod, list, nullptr, count) || count < 0)
            continue;
        text += " g=" + std::to_string(group) + " n=" + std::to_string(count);
        for (std::int32_t index = 0; index < count && index < 64; ++index) {
            void* itemArguments[]{&index};
            Object* page{};
            if (!runtime.Invoke(itemMethod, list, itemArguments, &page) || !page) continue;
            Root pageRoot(runtime, page);
            auto* pageClass = api.il2cpp_object_get_class(page);
            const std::string className =
                runtime.TypeName(api.il2cpp_class_get_type(pageClass));
            std::string pageName;
            if (auto* getName = MemberMethod(runtime, page, "get_name", {})) {
                Object* nameObject{};
                if (runtime.Invoke(getName, page, nullptr, &nameObject) && nameObject) {
                    if (const auto read = runtime.ReadString(nameObject, 96)) pageName = *read;
                }
            }
            text += " [" + pageName + " " + className + "]";
        }
    }
    LogCollect(c, CABBIRD_CORE_LOG_LEVEL_V1_INFO,
               "Kibo Egg Markers: current pages[" + text + "]");
}

void LogRewardPageNameConstants(ContextData& c, const Context& runtime) {
    HMODULE game = GetModuleHandleW(L"GameAssembly.dll");
    using ImageClassCount = std::size_t (*)(const CabbirdIl2CppImageV1*);
    using ImageClassAt = CabbirdIl2CppClassV1* (*)(const CabbirdIl2CppImageV1*, std::size_t);
    using ClassName = const char* (*)(CabbirdIl2CppClassV1*);
    using ClassNamespace = const char* (*)(CabbirdIl2CppClassV1*);
    using ClassGetFields = Field* (*)(CabbirdIl2CppClassV1*, void**);
    using FieldGetName = const char* (*)(Field*);
    auto countClasses = reinterpret_cast<ImageClassCount>(
        GetProcAddress(game, "il2cpp_image_get_class_count"));
    auto classAt = reinterpret_cast<ImageClassAt>(GetProcAddress(game, "il2cpp_image_get_class"));
    auto nameOf = reinterpret_cast<ClassName>(GetProcAddress(game, "il2cpp_class_get_name"));
    auto namespaceOf = reinterpret_cast<ClassNamespace>(
        GetProcAddress(game, "il2cpp_class_get_namespace"));
    auto getFields = reinterpret_cast<ClassGetFields>(
        GetProcAddress(game, "il2cpp_class_get_fields"));
    auto fieldName = reinterpret_cast<FieldGetName>(GetProcAddress(game, "il2cpp_field_get_name"));
    if (!game || !countClasses || !classAt || !nameOf || !getFields || !fieldName) return;
    const auto& api = runtime.Functions();
    std::size_t assemblyCount{};
    const auto** assemblies = api.il2cpp_domain_get_assemblies(api.il2cpp_domain_get(),
                                                              &assemblyCount);
    std::string text;
    int matched{};
    for (std::size_t assembly = 0; assemblies && assembly < assemblyCount && assembly < 512 &&
                                   text.size() < 4200;
         ++assembly) {
        auto* image = api.il2cpp_assembly_get_image(assemblies[assembly]);
        if (!image) continue;
        const auto total = countClasses(image);
        for (std::size_t index = 0; index < total && text.size() < 4200; ++index) {
            auto* klass = classAt(image, index);
            if (!klass) continue;
            const char* rawName = nameOf(klass);
            if (!rawName) continue;
            std::string lower(rawName);
            for (char& ch : lower)
                ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            const bool hit = lower.find("explorationreward") != std::string::npos ||
                             lower.find("commonreward") != std::string::npos ||
                             lower.find("getpetegg") != std::string::npos ||
                             lower.find("obtain") != std::string::npos ||
                             lower.find("cutin") != std::string::npos;
            if (!hit) continue;
            const char* ns = namespaceOf ? namespaceOf(klass) : nullptr;
            const std::string full = (ns && *ns ? std::string(ns) + "." : std::string()) + rawName;
            std::string fields;
            void* iterator{};
            while (auto* field = getFields(klass, &iterator)) {
                const char* name = fieldName(field);
                if (!name) continue;
                if ((api.il2cpp_field_get_flags(field) & 0x10u) == 0) continue;
                if (runtime.TypeName(api.il2cpp_field_get_type(field)) != "System.String") continue;
                Object* value{};
                api.il2cpp_field_static_get_value(field, &value);
                std::string stringValue;
                if (value) {
                    if (const auto read = runtime.ReadString(value, 128)) stringValue = *read;
                }
                if (stringValue.empty()) continue;
                fields += std::string(fields.empty() ? "" : ",") + name + "=" + stringValue;
                if (fields.size() > 320) break;
            }
            if (fields.empty()) continue;
            ++matched;
            text += std::string(text.empty() ? "" : " ") + full + "[" + fields + "]";
        }
    }
    LogCollect(c, CABBIRD_CORE_LOG_LEVEL_V1_INFO,
               "Kibo Egg Markers: reward page names matched=" + std::to_string(matched) +
                   " [" + text + "]");
}

void TickRewardWatch(ContextData& c, const Context& runtime) {
    if (!c.popupReady_.load()) return;
    const auto now = std::chrono::steady_clock::now();
    if (now < c.nextRewardWatch_) return;
    c.nextRewardWatch_ = now + std::chrono::milliseconds(700);
    // Detection + synthetic input dismissal only. No page-close API is called
    // here any more; those calls crashed the client.
    static_cast<void>(ProbeAndCloseRewardPages(c, runtime));
}


void StartScan(ContextData& c, const Context& runtime, Object* map, Object* manager,
               std::uint32_t worldId) {
    (void)manager;
    c.worldId_ = worldId;
    c.ids_.clear();
    c.idIndex_ = 0;
    c.eggs_.clear();
    c.seen_.clear();
    c.lastFailure_.clear();
    c.scanActive_ = c.scanDynamic_ = c.scanComplete_ = c.scanMissing_ = 0;
    c.scanUnknown_ = 0;
    SetPhase(c, State::Scanning);
    Object* local{};
    if (c.localField_) runtime.Functions().il2cpp_field_get_value(map, c.localField_, &local);
    c.idsFromClient_ = false;
    if (!CollectEggIds(c, runtime, map, local, c.ids_, c.idsFromClient_)) {
        c.lastFailure_ = "egg object enumeration unavailable";
        SetPhase(c, State::Error);
        LogMessage(c, c.loggedScan_, c.logScan + c.lastFailure_);
        c.nextScan_ = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        Publish(c, &runtime);
        return;
    }
    CollectDynamicEggs(c, runtime, map, worldId, c.eggs_);
    CollectNestEggs(c, runtime, map, local, manager, worldId, c.eggs_);
    if (!c.loggedObjectCounts_ && c.core && c.core->log && local) {
        c.loggedObjectCounts_ = true;
        const std::string counts = "Kibo Egg Markers: local object counts egg=" +
            std::to_string(c.ids_.size()) + " item=" + std::to_string(CountLocalType(c, runtime, local, "Item")) +
            " chest=" + std::to_string(CountLocalType(c, runtime, local, "Chest")) +
            " oculus=" + std::to_string(CountLocalType(c, runtime, local, "Oculus")) +
            " wumi=" + std::to_string(CountLocalType(c, runtime, local, "Wumi")) +
            " breakable=" + std::to_string(CountLocalType(c, runtime, local, "BreakableItem"));
        c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO, StringView(counts));
    }
    if (c.ids_.empty() && c.eggs_.empty()) {
        SetPhase(c, State::Empty);
        c.nextScan_ = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        Publish(c, &runtime);
    }
}

void StepScan(ContextData& c, const Context& runtime, Object* map, Object* manager) {
    std::uint32_t budget = 16;
    while (budget != 0 && c.idIndex_ < c.ids_.size()) {
        const std::int32_t id = c.ids_[c.idIndex_++];
        --budget;
        Marker marker;
        marker.id = id;
        Vec3 position{};
        std::int32_t spawner{};
        bool dynamic{};
        if (!ReadPosition(c, runtime, map, manager, id, static_cast<std::int32_t>(c.worldId_),
                          position, spawner, dynamic)) {
            ++c.scanMissing_;
            continue;
        }
        marker.position[0] = position.x;
        marker.position[1] = position.y;
        marker.position[2] = position.z;
        std::int32_t serverState{-99};
        const bool haveServerState = ReadServerComplete(c, runtime, map, id, serverState);
        marker.complete = haveServerState ? serverState == c.completeState_
                                          : ReadBool(runtime, MethodAt(c, Call::Complete), map, id, false);
        // A slot from the static world table with no live/dynamic record is not
        // confirmed; it may be an already-finished egg whose state has not synced.
        marker.dynamicSource = dynamic;
        // The badge marks only eggs whose completion state has not synced from
        // the server yet (or static-table slots with no live record). A synced
        // "uncollected" answer is a real egg and shows no badge.
        marker.unknown = !haveServerState || (!c.idsFromClient_ && !dynamic);
        // A dynamic record is only created once the game has actually spawned
        // the object, so it is positive evidence even when the native active
        // flag has not been refreshed yet.
        const bool active = ReadBool(runtime, MethodAt(c, Call::Active), map, id, false);
        marker.active = active || dynamic;
        if (active) ++c.scanNativeActive_;
        if (marker.active) ++c.scanActive_;
        if (dynamic) ++c.scanDynamic_;
        if (marker.complete) ++c.scanComplete_;
        if (marker.unknown) ++c.scanUnknown_;
        marker.name = SpawnerName(c, runtime, spawner);
        c.eggs_.push_back(std::move(marker));
    }
    if (c.idIndex_ < c.ids_.size()) {
        SetPhase(c, State::Scanning);
        return;
    }
    if (c.eggs_.empty() && !c.ids_.empty()) {
        c.lastFailure_ = "no Kibo egg position was readable";
        SetPhase(c, State::Error);
        LogMessage(c, c.loggedScan_, c.logScan + " " + c.lastFailure_);
        c.nextScan_ = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        Publish(c, &runtime);
        return;
    }
    UpdateNestCollection(c, runtime);
    c.scanComplete_ = 0;
    c.scanUnknown_ = 0;
    for (const auto& marker : c.eggs_) {
        if (marker.complete) ++c.scanComplete_;
        if (marker.unknown) ++c.scanUnknown_;
    }
    SetPhase(c, c.eggs_.empty() ? State::Empty : State::Ready);
    // Log per-marker state transitions so a marker that disappears when the
    // player walks over can be traced to completion sync or to the record going
    // away entirely.
    if (c.core && c.core->log) {
        std::unordered_map<std::int32_t, const Marker*> current;
        for (const auto& marker : c.eggs_) current.emplace(marker.id, &marker);
        for (const auto& marker : c.eggs_) {
            const auto found = c.lastComplete_.find(marker.id);
            const float distance = marker.distance;
            if (found != c.lastComplete_.end() && found->second != marker.complete) {
                c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO,
                            StringView("Kibo Egg Markers: marker complete id=" +
                                       std::to_string(marker.id) + " ->" +
                                       (marker.complete ? "1" : "0") + " dynamic=" +
                                       (marker.dynamicSource ? "1" : "0") + " active=" +
                                       (marker.active ? "1" : "0") + " unknown=" +
                                       (marker.unknown ? "1" : "0") + " dist=" +
                                       std::to_string(static_cast<int>(distance))));
            }
            c.lastComplete_[marker.id] = marker.complete;
        }
        for (auto it = c.lastComplete_.begin(); it != c.lastComplete_.end();) {
            if (current.find(it->first) != current.end()) {
                ++it;
                continue;
            }
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO,
                        StringView("Kibo Egg Markers: marker removed id=" +
                                   std::to_string(it->first)));
            it = c.lastComplete_.erase(it);
        }
    }
    c.nextScan_ = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    if (c.core && c.core->log &&
        (c.loggedWorld_ != c.worldId_ || c.loggedEggs_ != c.eggs_.size())) {
        c.loggedWorld_ = c.worldId_;
        c.loggedEggs_ = c.eggs_.size();
        const std::string message = "Kibo Egg Markers: world=" + std::to_string(c.worldId_) +
                                    " eggs=" + std::to_string(c.eggs_.size()) + " spawned=" +
                                    std::to_string(c.scanActive_) + " nativeActive=" +
                                    std::to_string(c.scanNativeActive_) + " dynamic=" +
                                    std::to_string(c.scanDynamic_) + " complete=" +
                                    std::to_string(c.scanComplete_) + " unknown=" +
                                    std::to_string(c.scanUnknown_) + " source=" +
                                    (c.idsFromClient_ ? "client" : "table") + " noPosition=" +
                                    std::to_string(c.scanMissing_);
        c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO, StringView(message));
    }
    Publish(c, &runtime);
}

CabbirdStatusV1 Tick(void* user, const CabbirdIl2CppApiV1* api) {
    auto& c = *static_cast<ContextData*>(user);
    if (!api || api->api_version != 1 || api->struct_size < sizeof(*api))
        return Status(CABBIRD_STATUS_V1_UNAVAILABLE);
    try {
        const Context runtime(*api);
        if (!Bind(c, runtime)) {
            if (c.state_ != State::Unavailable) {
                SetPhase(c, State::Unavailable);
                if (!c.bindFailure_.empty()) LogMessage(c, c.loggedBind_, c.logBind + c.bindFailure_);
                Publish(c, &runtime);
            }
            return cabbird::sdk::Ok();
        }
        // Always dismiss the egg acquisition page, even outside an auto run.
        TickRewardWatch(c, runtime);
        if (!c.pageNamesProbed_) {
            c.pageNamesProbed_ = true;
            LogRewardPageNameConstants(c, runtime);
            LogCurrentPages(c, runtime);
        }
        if (false && c.dump && !c.dumpRequested) {
            c.dumpRequested = true;
            CabbirdDumpRequestV1 request{sizeof(request)};
            request.flags = CABBIRD_DUMP_V1_FIELDS | CABBIRD_DUMP_V1_METHODS;
            request.image_filter = "Assembly-CSharp";
            request.image_filter_size = 16;
            request.class_filter = "KiboEggMap";
            request.class_filter_size = 10;
            const wchar_t path[] = L"D:\\Document\\DSH\\lsxy\\work\\mapnode-dump.cs";
            request.output_path = path;
            request.output_path_length = static_cast<std::uint32_t>(sizeof(path) / sizeof(path[0]) - 1);
            CabbirdDumpResultV1 result{sizeof(result)};
            const auto status = c.dump->run(c.dump->user, &request, &result);
            if (c.core && c.core->log) {
                const std::string message = "Kibo Egg Markers: TDWorldHud dump status=" +
                    std::to_string(status.code) + " state=" + std::to_string(result.state) +
                    " classes=" + std::to_string(result.class_count) + " methods=" + std::to_string(result.method_count);
                c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO, StringView(message));
            }
        }
        Object* world{};
        if (!InvokeObject(runtime, MethodAt(c, Call::World), nullptr, nullptr, world)) {
            SetPhase(c, State::Waiting);
            Publish(c, &runtime);
            return cabbird::sdk::Ok();
        }
        Root worldRoot(runtime, world);
        std::int32_t worldId{};
        if (!Value(runtime, MethodAt(c, Call::WorldId), world, nullptr, worldId) || worldId <= 0) {
            SetPhase(c, State::Waiting);
            Publish(c, &runtime);
            return cabbird::sdk::Ok();
        }
        const auto now = std::chrono::steady_clock::now();
        const bool worldChanged = worldId != static_cast<std::int32_t>(c.worldId_);
        if (worldChanged) {
            c.worldId_ = static_cast<std::uint32_t>(worldId);
            c.eggs_.clear();
            c.ids_.clear();
            c.idIndex_ = 0;
            c.seen_.clear();
            RestoreNativeGuide(c, runtime);
            RestoreWorldHudRange(c, runtime);
            DestroyCanvasOverlay(c, runtime);
            c.nativeHudRegistered_ = false;
            c.nativeHudIds_.clear();
            c.nextScan_ = {};
            c.loggedProjection_ = false;
            c.collectCommand_.store(0);
            c.collectTarget_ = 0;
            c.collectPending_ = 0;
            c.lastComplete_.clear();
            ReleasePlayerHold(c);
            SetCollectPhase(c, CollectPhase::Idle);
            SetPhase(c, State::Waiting);
            Publish(c, nullptr);
        }
        Object* scene{};
        if (!InvokeObject(runtime, MethodAt(c, Call::Scene), nullptr, nullptr, scene)) {
            SetPhase(c, State::Waiting);
            Publish(c, &runtime);
            return cabbird::sdk::Ok();
        }
        Root sceneRoot(runtime, scene);
        Object* map{};
        runtime.Functions().il2cpp_field_get_value(scene, c.mapField_, &map);
        if (!map) {
            SetPhase(c, State::Waiting);
            Publish(c, &runtime);
            return cabbird::sdk::Ok();
        }
        Root mapRoot(runtime, map);
        if (auto* preparedMethod = MethodAt(c, Call::Prepared)) {
            bool prepared{};
            if (!Value(runtime, preparedMethod, map, nullptr, prepared) || !prepared) {
                SetPhase(c, State::Waiting);
                Publish(c, &runtime);
                return cabbird::sdk::Ok();
            }
        }
        Object* manager{};
        InvokeObject(runtime, MethodAt(c, Call::MapManager), nullptr, nullptr, manager);
        Root managerRoot(runtime, manager);


        if (worldChanged || c.rescan.exchange(false) || now >= c.nextScan_) {
            StartScan(c, runtime, map, manager, static_cast<std::uint32_t>(worldId));
        }
        if (c.state_ == State::Scanning) StepScan(c, runtime, map, manager);
        // A pick-up request is only resolved once the scan has rebuilt the egg
        // list it names; during a scan the list is incomplete.
        if (c.state_ != State::Scanning) TickCollect(c, runtime, map);



        if (false) { c.canvasTried_ = true; ProbeHudConfigMap(c, runtime); }
        if (c.state_ != State::Scanning && now >= c.nextPublish_) Publish(c, &runtime);
        return cabbird::sdk::Ok();
    } catch (...) {
        SetPhase(c, State::Error);
        return Status(CABBIRD_STATUS_V1_FAILED);
    }
}

void CABBIRD_CALL DrawMarkers(void* user, const CabbirdUnityOverlayFrameV1* frame) noexcept {
    try {
        auto& c = *static_cast<ContextData*>(user);
        if (!frame || frame->struct_size < sizeof(*frame) || !frame->draw_line || !frame->draw_text ||
            !frame->measure_text)
            return;
        const auto settings = c.display.load();
        const auto snapshot = c.snapshot.load();
        if (!settings || !snapshot || !settings->enabled) return;
        if (c.textureReady_) return;
        if (snapshot->state == State::Unavailable) return;
        const float alpha = settings->color[3];
        const std::uint32_t color = CABBIRD_RGBA_V1(
            static_cast<unsigned>(settings->color[0] * 255.0f + 0.5f),
            static_cast<unsigned>(settings->color[1] * 255.0f + 0.5f),
            static_cast<unsigned>(settings->color[2] * 255.0f + 0.5f),
            static_cast<unsigned>(alpha * 255.0f + 0.5f));
        const std::uint32_t collected = CABBIRD_RGBA_V1(160, 160, 165, 130);
        for (auto iterator = snapshot->markers.rbegin(); iterator != snapshot->markers.rend();
             ++iterator) {
            const auto& marker = *iterator;
            if (marker.complete && !settings->showCollected) continue;
            if (!marker.active && !settings->showNotSpawned) continue;
            if (settings->hideNearby && marker.distance >= 0 &&
                marker.distance <= settings->nearbyDistance)
                continue;
            if (settings->maxDistance > 0 && marker.distance >= 0 &&
                marker.distance > settings->maxDistance)
                continue;
            float screen[2]{};
            if (marker.projected) {
                screen[0] = marker.screen[0] * static_cast<float>(frame->viewport_width);
                screen[1] = marker.screen[1] * static_cast<float>(frame->viewport_height);
            } else {
                if (!frame->project) continue;
                double depth{};
                if (!frame->project(frame->user, marker.position, screen, &depth)) continue;
            }
            if (!std::isfinite(screen[0]) || !std::isfinite(screen[1])) continue;
            const float viewportWidth = static_cast<float>(frame->viewport_width);
            const float viewportHeight = static_cast<float>(frame->viewport_height);
            const float margin = 14.0f;
            if (viewportWidth <= margin * 2.0f || viewportHeight <= margin * 2.0f) continue;
            const bool offscreen = screen[0] < margin || screen[1] < margin ||
                                   screen[0] > viewportWidth - margin ||
                                   screen[1] > viewportHeight - margin;
            screen[0] = std::clamp(screen[0], margin, viewportWidth - margin);
            screen[1] = std::clamp(screen[1], margin, viewportHeight - margin);
            const float size = 6.0f * settings->iconScale;
            const float x = screen[0];
            const float y = screen[1];
            const bool dim = marker.complete || !marker.active;
            const auto pixel = dim ? collected : color;
            const float thickness = 2.0f;
            if (offscreen) {
                const float dx = viewportWidth * 0.5f - x;
                const float dy = viewportHeight * 0.5f - y;
                const float length = std::sqrt(dx * dx + dy * dy);
                if (length > 0.001f)
                    frame->draw_line(frame->user, x, y, x + dx / length * 10.0f,
                                     y + dy / length * 10.0f, pixel, thickness);
            }
            const std::uint32_t egg = dim
                ? CABBIRD_RGBA_V1(160, 160, 165, 130)
                : CABBIRD_RGBA_V1(245, 245, 240, static_cast<unsigned>(alpha * 255.0f + 0.5f));
            const std::uint32_t chick = dim
                ? CABBIRD_RGBA_V1(160, 160, 165, 130)
                : CABBIRD_RGBA_V1(245, 200, 90, static_cast<unsigned>(alpha * 255.0f + 0.5f));
            const float radiusX = size * 0.9f;
            const float radiusY = size * 1.2f;
            float previousX = x;
            float previousY = y - radiusY;
            for (int segment = 1; segment <= 16; ++segment) {
                const float angle = -1.57079632679f + 6.28318530718f * segment / 16.0f;
                const float nextX = x + std::cos(angle) * radiusX;
                const float nextY = y + std::sin(angle) * radiusY;
                frame->draw_line(frame->user, previousX, previousY, nextX, nextY, egg, thickness);
                previousX = nextX;
                previousY = nextY;
            }
            frame->draw_line(frame->user, x - 2.0f, y, x + 2.0f, y, chick, thickness);
            frame->draw_line(frame->user, x, y - 2.0f, x, y + 2.0f, chick, thickness);
            if (marker.unknown) {
                float questionWidth{};
                float questionHeight{};
                if (frame->measure_text(frame->user, StringView("?"), 0.8f, &questionWidth,
                                        &questionHeight)) {
                    frame->draw_text(frame->user, StringView("?"),
                                     x + radiusX - questionWidth * 0.5f,
                                     y - radiusY - questionHeight, pixel, 0.8f);
                }
            }
            if (!settings->labels || marker.label.empty()) continue;
            float width{}, height{};
            if (!frame->measure_text(frame->user, StringView(marker.label), 1.0f, &width, &height))
                continue;
            float textX = x - width * 0.5f;
            float textY = y - size - height - 2.0f;
            if (textY < 2.0f) textY = y + size + 2.0f;
            textX = std::clamp(textX, 2.0f, std::max(2.0f, viewportWidth - width - 2.0f));
            frame->draw_text(frame->user, StringView(marker.label), textX, textY, pixel, 1.0f);
        }
    } catch (...) {
    }
}

void CABBIRD_CALL Update(void* user, double) noexcept {
    try {
        auto& c = *static_cast<ContextData*>(user);
        const auto now = std::chrono::steady_clock::now();
        if (now < c.nextTick_) return;
        c.nextTick_ = now + std::chrono::milliseconds(8);
        if (!c.il2cpp) {
            if (c.phase.load() != static_cast<int>(State::Unavailable)) {
                SetPhase(c, State::Unavailable);
                Publish(c, nullptr);
            }
            return;
        }
        const auto status = c.il2cpp->with_runtime(c.il2cpp->user, Tick, &c);
        if (!Succeeded(status)) {
            SetPhase(c, State::Unavailable);
            Publish(c, nullptr);
        }
    } catch (...) {
    }
}

std::string StatusText(ContextData& c, const Snapshot* snapshot) {
    if (!c.il2cpp) return c.text.Text("ui.unavailable", "Game services unavailable");
    const auto state = static_cast<State>(c.phase.load());
    switch (state) {
        case State::Waiting:
            return c.text.Text("ui.waiting", "Waiting for the world");
        case State::Scanning:
            return c.text.Text("ui.scanning", "Scanning the map");
        case State::Unavailable:
            return c.text.Text("ui.unavailable", "Game services unavailable");
        case State::Error:
            return c.text.Text("ui.error", "Scan failed, retrying");
        case State::Empty:
            return c.text.Text("ui.empty", "No Kibo eggs on this map");
        case State::Ready:
            break;
    }
    if (!snapshot) return c.text.Text("ui.waiting", "Waiting for the world");
    if (snapshot->total == 0) return c.text.Text("ui.empty", "No Kibo eggs on this map");
    const std::string uncollected = std::to_string(snapshot->uncollected);
    const std::string total = std::to_string(snapshot->total);
    const std::string_view arguments[]{uncollected, total};
    return c.text.Format("ui.summary", "Uncollected {0} / {1}", arguments);
}

std::string PickupStatusText(ContextData& c) {
    if (!c.pickupReady_.load())
        return c.text.Text("ui.pickup_unavailable", "Pick-up unavailable");
    const auto phase = static_cast<CollectPhase>(c.collectPhaseUi_.load());
    const std::string done = std::to_string(c.collectDoneUi_.load());
    const std::string_view arguments[]{done};
    switch (phase) {
        case CollectPhase::Idle:
            return {};
        case CollectPhase::Finished:
            return c.text.Format("pickup.auto_done", "Collected {0} eggs", arguments);
        case CollectPhase::Stopped:
            return c.text.Text("pickup.auto_stopped", "Auto collection stopped");
        case CollectPhase::Failed:
            return c.text.Text("pickup.failed", "Pick-up failed, see log");
        case CollectPhase::WaitingNew:
            return c.text.Text("pickup.auto_waiting", "Waiting for more eggs");
        default:
            return c.text.Format("pickup.auto_running", "Collecting, {0} done", arguments);
    }
}

std::string PickupStageText(ContextData& c) {
    const auto phase = static_cast<CollectPhase>(c.collectPhaseUi_.load());
    switch (phase) {
        case CollectPhase::Closing:
            return c.text.Text("pickup.closing", "Closing the reward page");
        case CollectPhase::Teleporting:
            return c.text.Text("pickup.moving", "Teleporting to the egg");
        case CollectPhase::Approaching:
            return c.text.Text("pickup.waiting", "Waiting for the egg to load");
        case CollectPhase::Interacting:
            return c.text.Text("pickup.interacting", "Picking up the egg");
        default:
            return {};
    }
}

void DrawContent(ContextData& c) {
    auto& s = c.settings;
    const auto before = s;
    const auto* ui = c.ui;
    const auto markersLabel = c.text.Text("ui.markers", "Show screen markers");
    ui->checkbox(ui->user, StringView(markersLabel), &s.enabled);
    const auto labelsLabel = c.text.Text("ui.labels", "Show distance");
    ui->checkbox(ui->user, StringView(labelsLabel), &s.labels);
    const auto collectedLabel = c.text.Text("ui.collected", "Show collected");
    ui->checkbox(ui->user, StringView(collectedLabel), &s.showCollected);
    const auto notSpawnedLabel = c.text.Text("ui.not_spawned", "Show not spawned slots");
    ui->checkbox(ui->user, StringView(notSpawnedLabel), &s.showNotSpawned);
    const auto rangeLabel = c.text.Text("ui.range", "Max distance (m, 0 = unlimited)");
    ui->slider_float(ui->user, StringView(rangeLabel), &s.maxDistance, 0, 1500);
    const auto hideNearbyLabel = c.text.Text("ui.hide_nearby", "Hide when close (native icon shown)");
    ui->checkbox(ui->user, StringView(hideNearbyLabel), &s.hideNearby);
    const auto nearbyLabel = c.text.Text("ui.nearby", "Hide within (m)");
    ui->slider_float(ui->user, StringView(nearbyLabel), &s.nearbyDistance, 0.0f, 100.0f);
    const auto scaleLabel = c.text.Text("ui.scale", "Marker size");
    ui->slider_float(ui->user, StringView(scaleLabel), &s.iconScale, 0.5f, 2.0f);
    if (false) {
        const auto colorLabel = c.text.Text("ui.color", "Marker color");
        ui->color_edit4(ui->user, StringView(colorLabel), s.color.data());
    }
    ui->separator(ui->user);
    const auto snapshot = c.snapshot.load();
    const auto status = StatusText(c, snapshot.get());
    ui->text(ui->user, StringView(status));
    const auto pickupStatus = PickupStatusText(c);
    if (!pickupStatus.empty()) ui->text(ui->user, StringView(pickupStatus));
    const auto pickupStage = PickupStageText(c);
    if (!pickupStage.empty()) ui->text(ui->user, StringView(pickupStage));
    if (!c.overlay) {
        const auto overlayText = c.text.Text("ui.overlay", "Screen drawing unavailable");
        ui->text(ui->user, StringView(overlayText));
    }
    const auto rescanLabel = c.text.Text("ui.rescan", "Rescan");
    if (ui->button(ui->user, StringView(rescanLabel), 0, 0)) c.rescan.store(true);
    const auto nestResetLabel = c.text.Text("ui.nest_reset", "Clear nest records");
    if (ui->button(ui->user, StringView(nestResetLabel), 0, 0)) {
        c.nestStates_.clear();
        c.nestStateDirty_ = true;
        SaveNestState(c);
        c.rescan.store(true);
        LogCollect(c, CABBIRD_CORE_LOG_LEVEL_V1_INFO,
                   "Kibo Egg Markers: nest records cleared");
    }
    if (c.pickupReady_.load()) {
        if (c.collectActiveUi_.load()) {
            const auto stopLabel = c.text.Text("ui.auto_stop", "Stop collecting");
            if (ui->button(ui->user, StringView(stopLabel), 0, 0)) c.collectCommand_.store(-1);
        } else if (c.popupReady_.load()) {
            const auto autoLabel = c.text.Text("ui.auto_collect", "Collect all eggs");
            if (ui->button(ui->user, StringView(autoLabel), 0, 0)) c.collectCommand_.store(-2);
        }
    }
    if (snapshot && !snapshot->markers.empty() && ui->begin_table) {
        if (ui->begin_table(ui->user, StringView("eggs"), 4, 0, 0, 260)) {
            ui->table_next_row(ui->user);
            const auto nameHeader = c.text.Text("table.name", "Name");
            const auto distanceHeader = c.text.Text("table.distance", "Distance");
            const auto stateHeader = c.text.Text("table.state", "State");
            const auto actionHeader = c.text.Text("table.action", "Action");
            ui->table_next_column(ui->user);
            ui->text(ui->user, StringView(nameHeader));
            ui->table_next_column(ui->user);
            ui->text(ui->user, StringView(distanceHeader));
            ui->table_next_column(ui->user);
            ui->text(ui->user, StringView(stateHeader));
            ui->table_next_column(ui->user);
            ui->text(ui->user, StringView(actionHeader));
            const auto collectedText = c.text.Text("status.collected", "Collected");
            const auto inactiveText = c.text.Text("status.inactive", "Not spawned");
            for (const auto& marker : snapshot->markers) {
                if (marker.complete && !s.showCollected) continue;
                if (!marker.active && !s.showNotSpawned) continue;
                ui->table_next_row(ui->user);
                ui->table_next_column(ui->user);
                ui->text(ui->user, StringView(marker.name.empty() ? c.fallbackName : marker.name));
                ui->table_next_column(ui->user);
                ui->text(ui->user, StringView(marker.distanceText));
                ui->table_next_column(ui->user);
                if (marker.complete) ui->text(ui->user, StringView(collectedText));
                else if (!marker.active) ui->text(ui->user, StringView(inactiveText));
                ui->table_next_column(ui->user);
                if (!marker.complete && marker.active &&
                    c.pickupReady_.load() && !c.collectActiveUi_.load()) {
                    // One widget id per row: a repeated ImGui label collapses to a
                    // single id, and then only the first row would ever react.
                    const std::string actionLabel =
                        c.text.Text("ui.pickup", "Go pick up") + "##pickup" +
                        std::to_string(marker.id);
                    if (ui->button(ui->user, StringView(actionLabel), 0, 0))
                        c.collectCommand_.store(marker.id);
                }
            }
            ui->end_table(ui->user);
        }
    }
    if (s != before) {
        c.display.store(std::make_shared<Settings>(s));
        if (!c.config.Queue(Json(s))) LogMessage(c, c.loggedSave_, c.logSave);
    }
}

bool TextureReady(ContextData& c) {
    if (c.textureReady_) return true;
    if (!c.texture || !c.textureHandle.id) return false;
    CabbirdTextureStateV1 state{sizeof(state)};
    if (!Succeeded(c.texture->state(c.texture->user, c.textureHandle, &state))) return false;
    if ((state.flags & CABBIRD_TEXTURE_STATE_V1_READY) != 0) {
        c.textureReady_ = true;
        return true;
    }
    if ((state.flags & CABBIRD_TEXTURE_STATE_V1_FAILED) != 0 && !c.loggedTexture_) {
        c.loggedTexture_ = true;
        if (c.core && c.core->log)
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING,
                        StringView("Kibo Egg Markers: native icon texture failed to decode"));
    }
    return false;
}

bool NestTextureReady(ContextData& c) {
    if (c.nestTextureReady_) return true;
    if (!c.texture || !c.nestTextureHandle.id) return false;
    CabbirdTextureStateV1 state{sizeof(state)};
    if (!Succeeded(c.texture->state(c.texture->user, c.nestTextureHandle, &state))) return false;
    if ((state.flags & CABBIRD_TEXTURE_STATE_V1_READY) != 0) {
        c.nestTextureReady_ = true;
        return true;
    }
    if ((state.flags & CABBIRD_TEXTURE_STATE_V1_FAILED) != 0 && !c.loggedNestTexture_) {
        c.loggedNestTexture_ = true;
        if (c.core && c.core->log)
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING,
                        StringView("Kibo Egg Markers: nest icon texture failed to decode"));
    }
    return false;
}

bool QuestionTextureReady(ContextData& c) {
    if (c.questionTextureReady_) return true;
    if (!c.texture || !c.questionTextureHandle.id) return false;
    CabbirdTextureStateV1 state{sizeof(state)};
    if (!Succeeded(c.texture->state(c.texture->user, c.questionTextureHandle, &state))) return false;
    if ((state.flags & CABBIRD_TEXTURE_STATE_V1_READY) != 0) {
        c.questionTextureReady_ = true;
        return true;
    }
    if ((state.flags & CABBIRD_TEXTURE_STATE_V1_FAILED) != 0 && !c.loggedQuestionTexture_) {
        c.loggedQuestionTexture_ = true;
        if (c.core && c.core->log)
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING,
                        StringView("Kibo Egg Markers: question icon texture failed to decode"));
    }
    return false;
}

void RequestIconTexture(ContextData& c) {
    if (!c.texture || c.textureRequested_) return;
    c.textureRequested_ = true;
    const auto requestTexture = [&](const char* path, CabbirdGenerationHandleV1& out) {
        CabbirdTextureRequestV1 request{sizeof(request)};
        request.relative_path = StringView(path);
        CabbirdGenerationHandleV1 handle{};
        const auto status = c.texture->request(c.texture->user, &request, &handle);
        if (!Succeeded(status) || !handle.id) {
            if (c.core && c.core->log)
                c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING,
                            StringView(std::string("Kibo Egg Markers: texture request rejected ") +
                                       path));
            return false;
        }
        out = handle;
        return true;
    };
    requestTexture("assets/kiboegg_glow.png", c.textureHandle);
    requestTexture("assets/nest_egg.png", c.nestTextureHandle);
    requestTexture("assets/question.png", c.questionTextureHandle);
}

void DrawNativeMarkers(ContextData& c, const CabbirdUiServiceV1* ui) {
    if (!ui || !c.texture || !c.textureReady_ || !ui->overlay_viewport_size ||
        !ui->overlay_text || !ui->overlay_measure_text)
        return;
    const auto settings = c.display.load();
    const auto snapshot = c.snapshot.load();
    if (!settings || !snapshot || !settings->enabled) return;
    if (snapshot->state == State::Unavailable) return;
    float viewportWidth{};
    float viewportHeight{};
    ui->overlay_viewport_size(ui->user, &viewportWidth, &viewportHeight);
    if (viewportWidth < 4.0f || viewportHeight < 4.0f) return;
    if (!c.loggedOverlay_ && c.core && c.core->log) {
        c.loggedOverlay_ = true;
        c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO,
                    StringView("Kibo Egg Markers: overlay viewport " +
                               std::to_string(static_cast<int>(viewportWidth)) + "x" +
                               std::to_string(static_cast<int>(viewportHeight))));
    }
    const float size = 63.0f * settings->iconScale;
    const float fontSize = 31.0f * settings->iconScale;
    const float centerX = viewportWidth * 0.5f;
    const float centerY = viewportHeight * 0.48f;

    const float radiusLeft = viewportWidth * 0.33f;
    const float radiusRight = viewportWidth * 0.33f;
    const float radiusTop = viewportHeight * 0.3043f;
    const float radiusBottom = viewportHeight * 0.3456f;

    const std::uint32_t white = CABBIRD_RGBA_V1(255, 255, 255, 255);
    const std::uint32_t greyTint = CABBIRD_RGBA_V1(150, 150, 155, 190);
    const std::uint32_t greyText = CABBIRD_RGBA_V1(205, 205, 210, 215);
    const std::uint32_t shadow = CABBIRD_RGBA_V1(12, 12, 14, 210);
    int diagDrawn{};
    int diagBehind{};
    int diagEdge{};
    int diagProjected{};
    int diagSkipped{};
    std::string diagFirstSkipped;
    std::string diagFirstBehind;
    const bool diag = false;
    if (diag) c.nextDrawDiag_ = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    for (auto iterator = snapshot->markers.rbegin(); iterator != snapshot->markers.rend();
         ++iterator) {
        const auto& marker = *iterator;
        if (marker.complete && !settings->showCollected) continue;
        if (!marker.active && !settings->showNotSpawned) continue;
        if (settings->hideNearby && marker.distance >= 0 &&
            marker.distance <= settings->nearbyDistance)
            continue;
        if (settings->maxDistance > 0 && marker.distance >= 0 &&
            marker.distance > settings->maxDistance)
            continue;
        const bool veryClose = marker.distance >= 0 && marker.distance <= 10.0f;
        float x{};
        float y{};
        bool edge = false;
        if (marker.projected) {
            x = marker.screen[0] * viewportWidth;
            y = marker.screen[1] * viewportHeight;
            const float verticalRadius = y < centerY ? radiusTop : radiusBottom;
            const float horizontalRadius = x < centerX ? radiusLeft : radiusRight;
            const float nx = (x - centerX) / horizontalRadius;
            const float ny = (y - centerY) / verticalRadius;
            const float square = nx * nx + ny * ny;
            if (!veryClose && square > 1.0f) {
                const float scale = 1.0f / std::sqrt(square);
                x = centerX + (x - centerX) * scale;
                y = centerY + (y - centerY) * scale;
                edge = true;
            }
        } else if (marker.behind && !veryClose) {
            const float dx = marker.dirX;
            const float dy = marker.dirY;
            const float verticalRadius = dy < 0.0f ? radiusTop : radiusBottom;
            const float horizontalRadius = dx < 0.0f ? radiusLeft : radiusRight;
            const float q = dx * dx / (horizontalRadius * horizontalRadius) +
                            dy * dy / (verticalRadius * verticalRadius);
            if (!(q > 0.0f)) continue;
            const float scale = 1.0f / std::sqrt(q);
            x = centerX + dx * scale;
            y = centerY + dy * scale;
            edge = true;
        } else {
            ++diagSkipped;
            if (diagFirstSkipped.empty()) {
                char buffer[128];
                std::snprintf(buffer, sizeof(buffer), " id=%d projected=%d behind=%d dist=%.0f",
                              marker.id, marker.projected ? 1 : 0, marker.behind ? 1 : 0,
                              marker.distance);
                diagFirstSkipped = buffer;
            }
            continue;
        }
        if (!std::isfinite(x) || !std::isfinite(y)) continue;
        if (marker.projected) ++diagProjected;
        ++diagDrawn;
        if (edge) ++diagEdge;
        if (marker.behind) {
            ++diagBehind;
            if (diagFirstBehind.empty()) {
                char buffer[160];
                std::snprintf(buffer, sizeof(buffer), " id=%d dir=(%.2f,%.2f) at=(%.0f,%.0f) edge=%d",
                              marker.id, marker.dirX, marker.dirY, x, y, edge ? 1 : 0);
                diagFirstBehind = buffer;
            }
        }
        const bool dim = marker.complete || !marker.active;
        const bool useNest = marker.nest && c.nestTextureReady_;
        const CabbirdGenerationHandleV1 iconHandle =
            useNest ? c.nestTextureHandle : c.textureHandle;
        // The nest art fills its canvas; the glow icon keeps a margin, so the
        // nest needs a smaller box to read at the same visual weight.
        const float iconWidth = useNest ? size * 0.70f : size;
        const float iconHeight = useNest ? iconWidth * (514.0f / 640.0f) : size;
        c.texture->draw_overlay(c.texture->user, iconHandle, x - iconWidth * 0.5f,
                                y - iconHeight * 0.5f, iconWidth, iconHeight,
                                dim ? greyTint : white);
        if (marker.unknown && !c.loggedBadgeDraw_ && c.core && c.core->log) {
            c.loggedBadgeDraw_ = true;
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO,
                        StringView("Kibo Egg Markers: badge draw id=" +
                                   std::to_string(marker.id) + " texture=" +
                                   (c.questionTextureReady_ ? "1" : "0")));
        }
        if (marker.unknown && c.questionTextureReady_) {
            // A question mark in the top-right corner marks an egg whose
            // completion state has not synced from the server yet.
            const float questionWidth = iconWidth / 4.0f;
            const float questionHeight = questionWidth * (210.0f / 123.0f);
            float questionX = x + iconWidth * 0.5f - questionWidth * 0.85f;
            float questionY = y - iconHeight * 0.5f - questionHeight * 0.30f;
            questionX = std::clamp(questionX, 2.0f,
                                   std::max(2.0f, viewportWidth - questionWidth - 2.0f));
            questionY = std::clamp(questionY, 2.0f,
                                   std::max(2.0f, viewportHeight - questionHeight - 2.0f));
            c.texture->draw_overlay(c.texture->user, c.questionTextureHandle, questionX,
                                    questionY, questionWidth, questionHeight, white);
        } else if (marker.unknown) {
            // Texture unavailable: a small text question mark still marks the
            // same top-right corner.
            const auto mark = StringView("?");
            const float markSize = fontSize * 0.45f;
            float markWidth{};
            float markHeight{};
            ui->overlay_measure_text(ui->user, mark, markSize, &markWidth, &markHeight);
            const float markX = x + iconWidth * 0.5f - markWidth;
            const float markY = y - iconHeight * 0.5f - markHeight * 0.1f;
            const std::uint32_t markColor = CABBIRD_RGBA_V1(255, 150, 40, 255);
            ui->overlay_text(ui->user, markX + 1.0f, markY + 1.0f, mark, shadow, markSize);
            ui->overlay_text(ui->user, markX, markY, mark, markColor, markSize);
        }
        if (marker.distanceText.empty()) continue;
        const auto label = StringView(marker.distanceText);
        float textWidth{};
        float textHeight{};
        ui->overlay_measure_text(ui->user, label, fontSize, &textWidth, &textHeight);
        const float textX = std::clamp(x - textWidth * 0.5f, 2.0f,
                                       std::max(2.0f, viewportWidth - textWidth - 2.0f));
        const float textY = y + iconHeight * 0.5f + 4.0f;
        const std::uint32_t fill = dim ? greyText : white;
        if (settings->labels) {
            ui->overlay_text(ui->user, textX + 2.0f, textY + 2.0f, label, shadow, fontSize);
            ui->overlay_text(ui->user, textX - 2.0f, textY + 2.0f, label, shadow, fontSize);
            ui->overlay_text(ui->user, textX + 2.0f, textY - 2.0f, label, shadow, fontSize);
            ui->overlay_text(ui->user, textX - 2.0f, textY - 2.0f, label, shadow, fontSize);
            ui->overlay_text(ui->user, textX - 0.7f, textY, label, fill, fontSize);
            ui->overlay_text(ui->user, textX + 0.7f, textY, label, fill, fontSize);
            ui->overlay_text(ui->user, textX, textY - 0.7f, label, fill, fontSize);
            ui->overlay_text(ui->user, textX, textY + 0.7f, label, fill, fontSize);
            ui->overlay_text(ui->user, textX, textY, label, fill, fontSize);
        }
        if (ui->overlay_line && marker.distance >= 0) {
            const float left = std::min(x - size * 0.5f, textX);
            const float right = std::max(x + size * 0.5f, textX + textWidth);
            const float top = y - size * 0.5f;
            const float bottom = textY + textHeight;
            const float circleX = (left + right) * 0.5f;
            const float circleY = (top + bottom) * 0.5f;
            const float boundsWidth = right - left;
            const float boundsHeight = bottom - top;
            const float radius =
                std::sqrt(boundsWidth * boundsWidth + boundsHeight * boundsHeight) * 0.5f + 2.0f;
            const float screenX = viewportWidth * 0.5f;
            const float screenY = viewportHeight * 0.5f;
            float dirX = x - screenX;
            float dirY = y - screenY;
            const float rayLength = std::sqrt(dirX * dirX + dirY * dirY);
            if (rayLength > 0.001f) {
                dirX /= rayLength;
                dirY /= rayLength;
            } else {
                dirX = 0.0f;
                dirY = -1.0f;
            }
            const float offsetX = screenX - circleX;
            const float offsetY = screenY - circleY;
            const float b = offsetX * dirX + offsetY * dirY;
            const float c = offsetX * offsetX + offsetY * offsetY - radius * radius;
            const float discriminant = b * b - c;
            float t = std::max(0.0f, -b);
            if (discriminant > 0.0f) {
                const float root = std::sqrt(discriminant);
                const float candidates[2] = {-b - root, -b + root};
                float bestT = -1.0f;
                float bestDistance = 0.0f;
                for (const float candidate : candidates) {
                    if (candidate <= 0.0f) continue;
                    const float candidateX = screenX + dirX * candidate;
                    const float candidateY = screenY + dirY * candidate;
                    const float deltaX = candidateX - x;
                    const float deltaY = candidateY - y;
                    const float distanceSquared = deltaX * deltaX + deltaY * deltaY;
                    if (bestT < 0.0f || candidate > bestT) {
                        bestT = candidate;
                        bestDistance = distanceSquared;
                    }
                }
                if (bestT > 0.0f) t = bestT;
            }
            const float positionX = screenX + dirX * t;
            const float positionY = screenY + dirY * t;
            const float towardX = dirX;
            const float towardY = dirY;
            const float tipX = positionX + towardX * 4.0f;
            const float tipY = positionY + towardY * 4.0f;
            const float backX = tipX - towardX * 8.0f;
            const float backY = tipY - towardY * 8.0f;
            const float sideX = -towardY * 5.0f;
            const float sideY = towardX * 5.0f;
            const std::uint32_t green = CABBIRD_RGBA_V1(90, 220, 100, 255);
            ui->overlay_line(ui->user, tipX, tipY, backX + sideX, backY + sideY, green, 4.0f);
            ui->overlay_line(ui->user, tipX, tipY, backX - sideX, backY - sideY, green, 4.0f);
        }
    }
    if (diag) {
        c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO,
                    StringView("Kibo Egg Markers: draw total=" + std::to_string(snapshot->markers.size()) +
                               " drawn=" + std::to_string(diagDrawn) + " edge=" +
                               std::to_string(diagEdge) + " behind=" + std::to_string(diagBehind) +
                               " snapProj=" + std::to_string(snapshot->projected) +
                               " proj=" + std::to_string(diagProjected) +
                               " skipped=" + std::to_string(diagSkipped) +
                               " state=" + std::to_string(static_cast<int>(snapshot->state)) +
                               diagFirstSkipped + diagFirstBehind));
    }
}

void CABBIRD_CALL Draw(void* user, const CabbirdUiServiceV1* uiService) noexcept {
    try {
        auto& c = *static_cast<ContextData*>(user);
        if (uiService) {
            if (c.texture && !c.textureRequested_) RequestIconTexture(c);
            static_cast<void>(TextureReady(c));
            static_cast<void>(NestTextureReady(c));
        static_cast<void>(QuestionTextureReady(c));
            DrawNativeMarkers(c, uiService);
        }
        if (!c.windows || !c.window.id) return;
        CabbirdWindowStateV1 state{sizeof(state)};
        if (!Succeeded(c.windows->state(c.windows->user, c.window, &state)) || !state.open) return;
        int visible{};
        if (!Succeeded(c.windows->begin(c.windows->user, c.window, 0, &visible))) return;
        struct End {
            ContextData& context;
            ~End() { context.windows->end(context.windows->user, context.window); }
        } end{c};
        if (!visible) return;
        DrawContent(c);
    } catch (...) {
    }
}

CabbirdStatusV1 CABBIRD_CALL RestoreGuideCallback(void* user,
                                                      const CabbirdIl2CppApiV1* api) noexcept {
    try {
        if (!api || api->api_version != 1 || api->struct_size < sizeof(*api))
            return Status(CABBIRD_STATUS_V1_UNAVAILABLE);
        auto& c = *static_cast<ContextData*>(user);
        const Context runtime(*api);
        RestoreNativeGuide(c, runtime);
        RestoreWorldHudRange(c, runtime);
        return cabbird::sdk::Ok();
    } catch (...) {
        return Status(CABBIRD_STATUS_V1_FAILED);
    }
}

CabbirdStatusV1 CABBIRD_CALL Cleanup(void* user) noexcept {
    try {
        auto& c = *static_cast<ContextData*>(user);
        if (!c.guideOwner_ && !c.hudOwner_) return cabbird::sdk::Ok();
        if (!c.il2cpp || !c.il2cpp->with_runtime) return Status(CABBIRD_STATUS_V1_UNAVAILABLE);
        const auto status = c.il2cpp->with_runtime(c.il2cpp->user, RestoreGuideCallback, &c);
        if (!Succeeded(status) && c.core && c.core->log)
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING,
                        StringView("Kibo Egg Markers: native guide range restore failed"));
        return status;
    } catch (...) {
        return Status(CABBIRD_STATUS_V1_FAILED);
    }
}

CabbirdStatusV1 CABBIRD_CALL Load(const CabbirdHostApiV1* host, void** output) noexcept {
    if (!host || !output) return Status(CABBIRD_STATUS_V1_INVALID_ARGUMENT);
    *output = nullptr;
    try {
        auto c = std::make_unique<ContextData>(host);
        c->core = Query<CabbirdCoreServiceV1>(host, CABBIRD_CORE_SERVICE_V1_ID);
        c->ui = Query<CabbirdUiServiceV1>(host, CABBIRD_UI_SERVICE_V1_ID);
        c->windows = Query<CabbirdWindowServiceV1>(host, CABBIRD_WINDOW_SERVICE_V1_ID);
        if (!c->ui || !c->ui->text || !c->ui->checkbox || !c->ui->slider_float || !c->ui->button ||
            !c->ui->separator || !c->ui->begin_table || !c->ui->table_next_row ||
            !c->ui->table_next_column || !c->ui->end_table)
            return Status(CABBIRD_STATUS_V1_UNAVAILABLE);
        if (!c->windows || !c->windows->register_window || !c->windows->release_window ||
            !c->windows->state || !c->windows->begin || !c->windows->end)
            return Status(CABBIRD_STATUS_V1_UNAVAILABLE);
        const auto bound = c->config.Bind(host, kConfigId, Schema());
        if (!Succeeded(bound)) return bound;
        try {
            if (const auto stored = c->config.Read()) {
                const auto loaded = stored->get<Settings>();
                if (Valid(loaded)) c->settings = loaded;
            }
        } catch (...) {
        }
        c->display.store(std::make_shared<Settings>(c->settings));
        c->il2cpp = Query<CabbirdIl2CppServiceV1>(host, CABBIRD_IL2CPP_SERVICE_V1_ID);
        if (c->il2cpp && !c->il2cpp->with_runtime) c->il2cpp = nullptr;
        c->metadata = Query<CabbirdUnityMetadataServiceV1>(host, CABBIRD_UNITY_METADATA_SERVICE_V1_ID);
        if (c->metadata && (!c->metadata->resolve_method || !c->metadata->resolve_instance_field))
            c->metadata = nullptr;
        c->player = Query<CabbirdUnityPlayerServiceV1>(host, CABBIRD_UNITY_PLAYER_SERVICE_V1_ID);
        if (c->player && !c->player->snapshot) c->player = nullptr;
        // Optional write half; BindPickup reports it unavailable when absent.
        c->teleport = Query<CabbirdUnityPlayerTeleportServiceV1>(
            host, CABBIRD_UNITY_PLAYER_TELEPORT_SERVICE_V1_ID);
        if (c->teleport && (!c->teleport->teleport || !c->teleport->state)) c->teleport = nullptr;
        c->motion = Query<CabbirdUnityPlayerMotionServiceV1>(
            host, CABBIRD_UNITY_PLAYER_MOTION_SERVICE_V1_ID);
        if (c->motion && (!c->motion->acquire || !c->motion->release)) c->motion = nullptr;
        c->dump = Query<CabbirdUnityDumpServiceV1>(host, CABBIRD_UNITY_DUMP_SERVICE_V1_ID);
        if (c->dump && (!c->dump->run || !c->dump->state)) c->dump = nullptr;
        c->overlay = Query<CabbirdUnityOverlayServiceV1>(host, CABBIRD_UNITY_OVERLAY_SERVICE_V1_ID);
        if (c->overlay && (!c->overlay->subscribe || !c->overlay->unsubscribe)) c->overlay = nullptr;
        c->texture = Query<CabbirdTextureServiceV1>(host, CABBIRD_TEXTURE_SERVICE_V1_ID);
        if (c->texture && (!c->texture->request || !c->texture->release || !c->texture->state ||
                           !c->texture->draw_overlay))
            c->texture = nullptr;
        c->lifecycle = Query<CabbirdGameLifecycleServiceV1>(host, CABBIRD_GAME_LIFECYCLE_SERVICE_V1_ID);
        if (!c->lifecycle || !c->lifecycle->register_stop_cleanup ||
            !c->lifecycle->unregister_stop_cleanup)
            return Status(CABBIRD_STATUS_V1_UNAVAILABLE);
        c->fallbackName = c->text.Text("egg.fallback", "Kibo egg");
        c->nestName = c->text.Text("egg.nest", "Nest egg");
        c->logBind = c->text.Text("log.bind", "Kibo Egg Markers: game metadata is incompatible");
        c->logScan = c->text.Text("log.scan", "Kibo Egg Markers: scan failed");
        c->logSave = c->text.Text("log.save", "Kibo Egg Markers: settings could not be saved");
        LoadNestState(*c);
        c->snapshot.store(std::make_shared<Snapshot>());
        const auto cleanup = c->lifecycle->register_stop_cleanup(c->lifecycle->user, Cleanup, c.get(),
                                                                  &c->cleanup);
        if (!Succeeded(cleanup)) return cleanup;
        *output = c.release();
        return cabbird::sdk::Ok();
    } catch (...) {
        return Status(CABBIRD_STATUS_V1_FAILED);
    }
}

CabbirdStatusV1 CABBIRD_CALL Start(void* user) noexcept {
    try {
        auto& c = *static_cast<ContextData*>(user);
        const auto title = c.text.Text("window.title", "Kibo Egg Markers");
        CabbirdWindowSpecV1 spec{sizeof(spec)};
        spec.id = StringView("kibo-egg-markers");
        spec.title = StringView(title);
        spec.initial_width = 420.0f;
        spec.initial_height = 460.0f;
        spec.minimum_width = 100.0f;
        spec.minimum_height = 100.0f;
        spec.maximum_width = 4096.0f;
        spec.maximum_height = 4096.0f;
        spec.default_open = 1;
        const auto status = c.windows->register_window(c.windows->user, &spec, &c.window);
        if (!Succeeded(status)) return status;
        if (c.overlay) {
            const auto subscribed =
                c.overlay->subscribe(c.overlay->user, DrawMarkers, user, &c.subscription);
            if (!Succeeded(subscribed)) {
                c.subscription = {};
                c.overlay = nullptr;
                LogMessage(c, c.loggedScan_, c.logScan + " overlay subscribe failed");
            }
        }
        return cabbird::sdk::Ok();
    } catch (...) {
        return Status(CABBIRD_STATUS_V1_FAILED);
    }
}

CabbirdStatusV1 CABBIRD_CALL Stop(void* user, std::uint32_t) noexcept {
    try {
        auto& c = *static_cast<ContextData*>(user);
        auto result = cabbird::sdk::Ok();
        if (c.subscription.id && c.overlay) {
            result = c.overlay->unsubscribe(c.overlay->user, c.subscription);
            if (result.code == CABBIRD_STATUS_V1_NOT_FOUND) result = cabbird::sdk::Ok();
            if (Succeeded(result)) c.subscription = {};
        }
        if (c.texture && c.textureHandle.id) {
            static_cast<void>(c.texture->release(c.texture->user, c.textureHandle));
            c.textureHandle = {};
            c.textureReady_ = false;
        }
        if (c.texture && c.nestTextureHandle.id) {
            static_cast<void>(c.texture->release(c.texture->user, c.nestTextureHandle));
            c.nestTextureHandle = {};
            c.nestTextureReady_ = false;
        }
        SaveNestState(c);
        const bool saved = c.config.Stop();
        if (!saved) LogMessage(c, c.loggedSave_, c.logSave);
        if (c.window.id) {
            const auto released = c.windows->release_window(c.windows->user, c.window);
            if (Succeeded(released) || released.code == CABBIRD_STATUS_V1_NOT_FOUND) c.window = {};
        }
        if (c.cleanup.id && c.lifecycle) {
            const auto unregistered = c.lifecycle->unregister_stop_cleanup(c.lifecycle->user, c.cleanup);
            if (!Succeeded(unregistered) && unregistered.code != CABBIRD_STATUS_V1_NOT_FOUND)
                result = unregistered;
            c.cleanup = {};
        }
        if (!Succeeded(result)) return result;
        return saved ? cabbird::sdk::Ok() : Status(CABBIRD_STATUS_V1_FAILED);
    } catch (...) {
        return Status(CABBIRD_STATUS_V1_FAILED);
    }
}

void CABBIRD_CALL Unload(void* user) noexcept {
    try {
        delete static_cast<ContextData*>(user);
    } catch (...) {
    }
}
}  // namespace

CABBIRD_SDK_EXPORT CabbirdStatusV1 CABBIRD_CALL CabbirdPluginEntryV1(
    CabbirdPluginDescriptorV1* descriptor) {
    if (!descriptor || descriptor->struct_size < sizeof(*descriptor))
        return {CABBIRD_STATUS_V1_INVALID_ARGUMENT, 0, {}};
    *descriptor = {sizeof(*descriptor),
                   CABBIRD_PLUGIN_API_V1_MAJOR,
                   CABBIRD_PLUGIN_API_V1_MINOR,
                   cabbird::sdk::StringView(kPluginId),
                   cabbird::sdk::StringView("Kibo Egg Markers"),
                   cabbird::sdk::StringView("\xE7\xB1\xB3"),
                   cabbird::sdk::StringView("1.4.12"),
                   Load,
                   Start,
                   Stop,
                   Unload,
                   Update,
                   Draw};
    return cabbird::sdk::Ok();
}
