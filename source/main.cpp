#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <atomic>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "chat_bubble.h"
#include "external/MinHook/include/MinHook.h"
#include "player_tag_vitals.h"
#include "render_loop_hook.h"

static_assert(sizeof(void*) == 4, "tagOnPlayer.asi must be built for Win32.");

namespace {

constexpr DWORD kGtaLoadStateAddress = 0x00C8D4C0;
constexpr std::uintptr_t kTheCameraAddress = 0x00B6F028;
constexpr unsigned int kHeadBoneId = 8;
constexpr std::uint16_t kMaxPlayerSlots = 1004;
constexpr std::uint32_t kNameTagsDrawDistanceOffset = 0x27;
constexpr std::uint32_t kNameTagsLineOfSightOffset = 0x2F;
constexpr std::uint32_t kNameTagsEnabledOffset = 0x38;
constexpr D3DCOLOR kFallbackLabelColor = 0xFFFFFFFFu;

constexpr char kConfigSection[] = "Settings";
constexpr char kConfigKeyCommand[] = "Command";
constexpr char kConfigKeyEnabled[] = "EnabledByDefault";
constexpr char kConfigKeyDrawHealthBar[] = "DrawHealthBar";
constexpr char kConfigKeyDrawArmorBar[] = "DrawArmorBar";
constexpr char kConfigKeyMirrorOwnChatBubble[] = "MirrorOwnChatBubble";
constexpr char kConfigKeyChatBubbleLifeMs[] = "ChatBubbleLifeMs";
constexpr char kConfigKeyOwnChatBubbleColor[] = "OwnChatBubbleColor";
/** Дефолт ширины строки бабла (px), если INI без ключа; по rizin во всех строках `kSupportedVersions` — **257** (`push 0x101` перед внутренним `DrawText`). */
constexpr char kConfigKeyOverlayBubbleLinePx[] = "OverlayBubbleLinePx";
constexpr char kConfigKeyStackChatBubbles[] = "StackChatBubbles";
constexpr char kConfigKeyStackedChatBubbleMax[] = "StackedChatBubbleMax";
constexpr char kConfigKeyStackedChatBubbleMarginPx[] = "StackedChatBubbleMarginPx";
constexpr char kDefaultCommand[] = "/tagon";
constexpr std::size_t kToggleCommandMax = 64;
constexpr char kOverlaySection[] = "OverlayCommands";

struct CVector {
    float x;
    float y;
    float z;
};

struct GameSimpleTransform {
    CVector position;
    float heading;
};

struct GameMatrix {
    CVector right;
    std::uint32_t flags0;
    CVector up;
    std::uint32_t flags1;
    CVector at;
    std::uint32_t flags2;
    CVector pos;
    std::uint32_t flags3;
    void* attachedMatrix;
    bool ownsAttachedMatrix;
    char pad[3];
};

struct GamePlaceable {
    void* vtable;
    GameSimpleTransform placement;
    GameMatrix* matrix;
};

struct GameCamera {
    GamePlaceable placeable;
};

struct SampCameraAim {
    CVector front;
    CVector source;
};

struct SampScriptCommand {
    std::uint16_t opcode;
    char argumentTypes[16];
};

constexpr SampScriptCommand kIsLineOfSightClear{0x06BD, "ffffffiiiii"};

constexpr std::array<SampVersionInfo, 8> kSupportedVersions{{
    // chatBubbleDrawOffset — RVA CChatBubble::Draw (канон SAMP-API / rizin); chatBubbleLocalSkipJeRva — начало near-je
    // «пропуск слота», если флаг видимости бабла нулевой (в т.ч. локальный игрок); патч: 6×NOP поверх 0F 84 …
    {0x31DF13, SampVersion::R1,    "R1",    0x0021A0F8, 0x0021A0B0, 0x00070D40, 0x0006FC30, 0x00065C60, 0x000686A0, 0x000686B0, 0x000686C0, 0x00068FD0, 0x00068670, 0x000689C0, 0x00068D67, 0x00068D6D, 0x00068DB6, 0x00001160, 0x00001A30, 0x00013CE0, 0x00003D90, 0x000A65A0, 0x000A6610, 0x000A6650, 0x000A8D70, 0x00000004, 0x00000000, 0x000057F0, 0x0021A0DC, 0x00063250, 0x00063310, 0x000633DA, 0x000633B7, 0x000633BF, 0x000633F4, 0x00063495, 0x00000000, 0x00000000, kChatBubblePoolTrampEcxJe8, 0x000D795C, 257, 0x0007119A, 0x0021A0F0, 0x00062EF0,
        {0x3C5, 0xC, 0x146, 0x1AC, 0x9A7D0, 0x9AA10, 0xA8D20, 0xA6880, 0x1170, 0x1110, 0xB18B0, 0x9A150, 0x98320, 0xABCD0}},
    {0x3195DD, SampVersion::R2,    "R2",    0x0021A100, 0x0021A0B8, 0x00070DE0, 0x0006FCD0, 0x00065D30, 0x00068770, 0x00068780, 0x00068790, 0x000690A0, 0x00068740, 0x00068A90, 0x00068E37, 0x00068E3D, 0x00068E86, 0x00001170, 0x00001A40, 0x00013DA0, 0x00003DA0, 0x000A6770, 0x000A67E0, 0x000A6820, 0x000A8F40, 0x00000000, 0x00000000, 0x000058C0, 0x0021A0E4, 0x00063320, 0x000633E0, 0x000634AA, 0x00063481, 0x0006348C, 0x000634C3, 0x00063564, 0x00000000, 0x00000000, kChatBubblePoolTrampEcxLeaJe11, 0x000D796C, 257, 0x0007123A, 0x0021A0F8, 0x00062FC0,
        {0x3C1, 0xF4, 0x108, 0x1D0, 0x9A870, 0x9AAB0, 0xA8EF0, 0xA6A50, 0x1180, 0x1120, 0xB1A80, 0x9A1F0, 0x983C0, 0xABEA0}},
    {0x0CC490, SampVersion::R3,    "R3",    0x0026E8DC, 0x0026E890, 0x00074C30, 0x00073B20, 0x00069190, 0x0006C610, 0x0006C620, 0x0006C630, 0x0006CF40, 0x0006C5E0, 0x0006C930, 0x0006CCD7, 0x0006CCDD, 0x0006CD26, 0x00001160, 0x00001A30, 0x00016F00, 0x00003DA0, 0x000AB430, 0x000AB480, 0x000AB4C0, 0x000ADC00, 0x00002F1C, 0x00000000, 0x00005820, 0x0026E8C0, 0x000666A0, 0x00066760, 0x0006682C, 0x00066805, 0x0006680D, 0x00066846, 0x000668E7, 0x00000000, 0x00000000, kChatBubblePoolTrampEdxJe8, 0x000E9C3C, 257, 0x0007508A, 0x0026E8D4, 0x00066340,
        {0x3D5, 0xF4, 0x108, 0x1D0, 0x9EA80, 0x9ECC0, 0xADBB0, 0xAB6F0, 0x1170, 0x1110, 0xB7530, 0x9E400, 0x9C270, 0xB1A40}},
    {0x0CC4D0, SampVersion::R3_1,  "R3-1",  0x0026E8DC, 0x0026E890, 0x00074C30, 0x00073B20, 0x00069190, 0x0006C610, 0x0006C620, 0x0006C630, 0x0006CF40, 0x0006C5E0, 0x0006C930, 0x0006CCD7, 0x0006CCDD, 0x0006CD26, 0x00001160, 0x00001A30, 0x00016F00, 0x00003DA0, 0x000AB450, 0x000AB4C0, 0x000AB500, 0x000ADBF0, 0x00002F1C, 0x00000000, 0x00005820, 0x0026E8C0, 0x000666A0, 0x00066760, 0x0006682C, 0x00066805, 0x0006680D, 0x00066846, 0x000668E7, 0x00000000, 0x00000000, kChatBubblePoolTrampEdxJe8, 0x000E9C3C, 257, 0x0007508A, 0x0026E8D4, 0x00066340,
        {0x3D5, 0xF4, 0x108, 0x1D0, 0x9EA80, 0x9ECC0, 0xADBF0, 0xAB730, 0x1170, 0x1110, 0xB7570, 0x9E400, 0x9C270, 0xB1A80}},
    {0x0CBCB0, SampVersion::R4,    "R4",    0x0026EA0C, 0x0026E9C0, 0x00075360, 0x00074240, 0x000698C0, 0x0006CD40, 0x0006CD50, 0x0006CD60, 0x0006D670, 0x0006CD10, 0x0006D060, 0x0006D407, 0x0006D40D, 0x0006D456, 0x00001170, 0x00001A40, 0x00017570, 0x00003F10, 0x000ABCF0, 0x000ABD60, 0x000ABDA0, 0x000AE490, 0x0000000C, 0x00000104, 0x00005918, 0x0026E9F0, 0x00066DD0, 0x00066E90, 0x00066F60, 0x00066F31, 0x00066F3C, 0x00066F7C, 0x0006701D, 0x00000000, 0x00000000, kChatBubblePoolTrampEcxLeaJe11, 0x000E9C94, 257, 0x000757CA, 0x0026EA04, 0x00066A70,
        {0x3D5, 0xF0, 0x108, 0x1D0, 0x9F1C0, 0x9F400, 0xAE490, 0xABFD0, 0x1180, 0x1120, 0xB7E10, 0x9EB40, 0x9C9B0, 0xB2320}},
    {0x0CBCD0, SampVersion::R4_2,  "R4-2",  0x0026EA0C, 0x0026E9C0, 0x00075390, 0x00074270, 0x00069900, 0x0006CD80, 0x0006CD90, 0x0006CDA0, 0x0006D6B0, 0x0006CD50, 0x0006D0A0, 0x0006D447, 0x0006D44D, 0x0006D496, 0x00001170, 0x00001A40, 0x000175C0, 0x00003F20, 0x000ABD20, 0x000ABD90, 0x000ABDD0, 0x000AE4C0, 0x00000004, 0x00000104, 0x00005A10, 0x0026E9F0, 0x00066E10, 0x00066ED0, 0x00066FA0, 0x00066F6E, 0x00066F79, 0x00066FBC, 0x0006705D, 0x00000000, 0x00000000, kChatBubblePoolTrampEcxLeaJe11, 0x000E9C94, 257, 0x000757F9, 0x0026EA04, 0x00066AB0,
        {0x3D5, 0xF0, 0x108, 0x1D0, 0x9F1F0, 0x9F430, 0xAE4C0, 0xAC000, 0x1180, 0x1120, 0xB7E40, 0x9EB70, 0x9C9E0, 0xB2350}},
    {0x0CBC90, SampVersion::R5_1,  "R5-1",  0x0026EB94, 0x0026EB48, 0x00075330, 0x00074210, 0x00069900, 0x0006CD80, 0x0006CD90, 0x0006CDA0, 0x0006D6B0, 0x0006CD50, 0x0006D0A0, 0x0006D447, 0x0006D44D, 0x0006D496, 0x00001170, 0x00001A40, 0x000175C0, 0x00003F20, 0x000ABCE0, 0x000ABD50, 0x000ABD90, 0x000AE480, 0x00000004, 0x00000104, 0x00005A10, 0x0026EB78, 0x00066E10, 0x00066ED0, 0x00066FA0, 0x00066F6E, 0x00066F79, 0x00066FBC, 0x0006705D, 0x00000000, 0x00000000, kChatBubblePoolTrampEcxLeaJe11, 0x000E9C94, 257, 0x00075799, 0x0026EB8C, 0x00066AB0,
        {0x3D5, 0xF0, 0x108, 0x1D0, 0x9F190, 0x9F3D0, 0xAE480, 0xABFC0, 0x1180, 0x1120, 0xB7E00, 0x9EB10, 0x9C980, 0xB2310}},
    {0x0FDB60, SampVersion::DL_R1, "DL-R1", 0x002ACA24, 0x002AC9D8, 0x00074DC0, 0x00073CB0, 0x00069340, 0x0006C7C0, 0x0006C7D0, 0x0006C7E0, 0x0006D0F0, 0x0006C790, 0x0006CAE0, 0x0006CE87, 0x0006CE8D, 0x0006CED6, 0x00001170, 0x00001A80, 0x000170D0, 0x00003E20, 0x000AB900, 0x000AB970, 0x000AB9B0, 0x000AE080, 0x00000000, 0x00000000, 0x00005860, 0x002ACA08, 0x00066890, 0x00066950, 0x00066A1A, 0x000669F1, 0x000669FC, 0x00066A33, 0x00066AD4, 0x00066A03, 0x00066A0A, kChatBubblePoolTrampEcxLeaJe11, 0x0011BCCC, 257, 0x0007521A, 0x002ACA1C, 0x00066530,
        {0x3D5, 0xF4, 0x12C, 0x1D4, 0x9EFD0, 0x9F210, 0xAE080, 0xABBE0, 0x1180, 0x1120, 0xB7940, 0x9E950, 0x9C400, 0xB1F10}},
}};

using SendCommandFn = void(__thiscall*)(void*, const char*);

struct PluginState {
    HMODULE pluginModule = nullptr;
    HMODULE sampModule = nullptr;
    std::uintptr_t sampBase = 0;
    const SampVersionInfo* version = nullptr;
    std::atomic<bool> hooksOperational{false};
    std::atomic<bool> bubbleHooksAvailable{false};
    bool renderEnabled = true;
    bool drawHealthBar = true;
    bool drawArmorBar = true;
    bool mirrorOwnChatBubble = false;
    int chatBubbleLifeMs = chat_bubble::kDefaultLifeMs;
    D3DCOLOR ownChatBubbleColor = kFallbackLabelColor;
    /** `0` — не вставлять `\n` перед `{RRGGBB}`; иначе макс. ширина строки (px), R1 из rizin. */
    int overlayBubbleLinePx = chat_bubble::kDefaultOverlayLinePx;
    bool stackChatBubbles = false;
    int stackedChatBubbleMax = chat_bubble::kDefaultStackMax;
    int stackedChatBubbleMarginPx = chat_bubble::kDefaultStackMarginPx;
    char toggleCommand[kToggleCommandMax] = "/tagon";
    std::array<chat_bubble::OverlayCommandRule, chat_bubble::kOverlayMaxRules> overlayRules{};
    unsigned int overlayRuleCount = 0;
};

PluginState g_state;
SendCommandFn g_originalSendCommand = nullptr;
static char g_tagOnPlayerIniPath[MAX_PATH] = {};
volatile std::uint8_t g_skipLocalHealthBarHp = 0;
void* g_originalHealthBarHpGate = nullptr;
void* g_healthBarHpGateSkip = nullptr;
void* g_healthBarHpGateTarget = nullptr;
void* g_renderLoopHealthPostTarget = nullptr;
void* g_originalRenderLoopHealthPost = nullptr;
void* g_renderLoopLabelPostTarget = nullptr;
void* g_originalRenderLoopLabelPost = nullptr;
bool g_renderLoopCallsSuppressed = false;

extern "C" __declspec(naked) void HealthBarHpGateTrampoline() {
    __asm {
        cmp byte ptr [g_skipLocalHealthBarHp], 0
        jne skipHp

        jmp dword ptr [g_originalHealthBarHpGate]

    skipHp:
        jmp dword ptr [g_healthBarHpGateSkip]
    }
}

bool StrEqualNoCase(const char* a, const char* b) {
    while (*a && *b) {
        char ca = *a;
        char cb = *b;
        if (ca >= 'A' && ca <= 'Z') ca += 32;
        if (cb >= 'A' && cb <= 'Z') cb += 32;
        if (ca != cb) return false;
        ++a;
        ++b;
    }
    return *a == *b;
}

const char* SkipSpaces(const char* p) {
    while (*p == ' ' || *p == '\t') {
        ++p;
    }
    return p;
}

bool FirstTokenEqualsNoCase(const char* line, const char* cmd) {
    const char* p = SkipSpaces(line);
    for (; *cmd; ++cmd, ++p) {
        char c = *p;
        char d = *cmd;
        if (d >= 'A' && d <= 'Z') {
            d += 32;
        }
        if (c >= 'A' && c <= 'Z') {
            c += 32;
        }
        if (c != d) {
            return false;
        }
    }
    return *p == '\0' || *p == ' ' || *p == '\t';
}

const char* RestAfterFirstToken(const char* line) {
    const char* p = SkipSpaces(line);
    while (*p != '\0' && *p != ' ' && *p != '\t') {
        ++p;
    }
    return SkipSpaces(p);
}

bool PrepareHealthBarHpGate() {
    if (g_state.drawHealthBar || !g_state.drawArmorBar) {
        return true;
    }
    if (g_state.version == nullptr || g_state.sampBase == 0) {
        return false;
    }

    static constexpr std::uint8_t kExpectedPatch[] = {0x8B, 0x06, 0x8B, 0x10, 0x6A, 0x44};
    static constexpr std::uint8_t kExpectedResume[] = {0x50, 0xFF, 0x92, 0x64, 0x01, 0x00, 0x00};
    static constexpr std::uint8_t kExpectedSkip[] = {0xD9, 0x84, 0x24, 0x84, 0x00, 0x00, 0x00};

    auto* const patchAt = reinterpret_cast<std::uint8_t*>(
        g_state.sampBase + g_state.version->healthBarHpGatePatchRva);
    auto* const resumeAt = reinterpret_cast<std::uint8_t*>(
        g_state.sampBase + g_state.version->healthBarHpGateResumeRva);
    auto* const skipAt = reinterpret_cast<std::uint8_t*>(
        g_state.sampBase + g_state.version->healthBarHpGateSkipRva);
    if (std::memcmp(patchAt, kExpectedPatch, sizeof(kExpectedPatch)) != 0
        || std::memcmp(resumeAt, kExpectedResume, sizeof(kExpectedResume)) != 0
        || std::memcmp(skipAt, kExpectedSkip, sizeof(kExpectedSkip)) != 0) {
        return false;
    }

    g_healthBarHpGateSkip = skipAt;
    g_healthBarHpGateTarget = patchAt;
    if (MH_CreateHook(
            patchAt,
            reinterpret_cast<void*>(&HealthBarHpGateTrampoline),
            &g_originalHealthBarHpGate)
        != MH_OK) {
        g_healthBarHpGateSkip = nullptr;
        g_healthBarHpGateTarget = nullptr;
        return false;
    }
    if (MH_QueueEnableHook(patchAt) != MH_OK) {
        const MH_STATUS removeStatus = MH_RemoveHook(patchAt);
        if (removeStatus == MH_OK || removeStatus == MH_ERROR_NOT_CREATED) {
            g_originalHealthBarHpGate = nullptr;
            g_healthBarHpGateSkip = nullptr;
            g_healthBarHpGateTarget = nullptr;
        }
        return false;
    }
    return true;
}

bool RollbackHealthBarHpGate() {
    if (g_healthBarHpGateTarget == nullptr) {
        g_originalHealthBarHpGate = nullptr;
        g_healthBarHpGateSkip = nullptr;
        return true;
    }

    const MH_STATUS status = MH_RemoveHook(g_healthBarHpGateTarget);
    if (status == MH_OK || status == MH_ERROR_NOT_CREATED) {
        g_originalHealthBarHpGate = nullptr;
        g_healthBarHpGateSkip = nullptr;
        g_healthBarHpGateTarget = nullptr;
        return true;
    }
    return false;
}

const SampVersionInfo* DetectSampVersion(HMODULE sampModule) {
    if (sampModule == nullptr) {
        return nullptr;
    }

    const auto* dosHeader = reinterpret_cast<const IMAGE_DOS_HEADER*>(sampModule);
    if (dosHeader->e_magic != IMAGE_DOS_SIGNATURE) {
        return nullptr;
    }

    const auto* ntHeaders = reinterpret_cast<const IMAGE_NT_HEADERS32*>(
        reinterpret_cast<const std::uint8_t*>(sampModule) + dosHeader->e_lfanew);
    if (ntHeaders->Signature != IMAGE_NT_SIGNATURE) {
        return nullptr;
    }

    const DWORD entryPoint = ntHeaders->OptionalHeader.AddressOfEntryPoint;
    for (const auto& version : kSupportedVersions) {
        if (version.entryPointRva == entryPoint) {
            return &version;
        }
    }
    return nullptr;
}

template <typename T>
T* ReadGlobalObject(std::uint32_t offset) {
    if (g_state.sampBase == 0) {
        return nullptr;
    }

    return *reinterpret_cast<T**>(g_state.sampBase + offset);
}

template <typename Ret, typename... Args>
Ret CallThis(void* thisPtr, std::uint32_t offset, Args... args) {
    using Function = Ret(__thiscall*)(void*, Args...);
    return reinterpret_cast<Function>(g_state.sampBase + offset)(thisPtr, args...);
}

CVector GetCameraPosition() {
    const auto* camera = reinterpret_cast<const GameCamera*>(kTheCameraAddress);
    if (camera->placeable.matrix != nullptr) {
        return camera->placeable.matrix->pos;
    }
    return camera->placeable.placement.position;
}

float CalculateDistance(const CVector& from, const CVector& to) {
    const float dx = from.x - to.x;
    const float dy = from.y - to.y;
    const float dz = from.z - to.z;
    return std::sqrt((dx * dx) + (dy * dy) + (dz * dz));
}

template <typename T>
T ReadField(const void* object, std::uint32_t offset) {
    T value;
    std::memcpy(&value, static_cast<const std::uint8_t*>(object) + offset, sizeof(value));
    return value;
}

struct LocalPlayer {
    void* pool = nullptr;
    void* localPlayer = nullptr;
    void* ped = nullptr;
};

bool ReadLocalPlayer(void* netGame, LocalPlayer& result) {
    void* const playerPool = CallThis<void*>(netGame, g_state.version->getPlayerPoolOffset);
    if (playerPool == nullptr) {
        return false;
    }

    void* const localPlayer = CallThis<void*>(playerPool, g_state.version->getLocalPlayerOffset);
    if (localPlayer == nullptr) {
        return false;
    }

    void* const ped = ReadField<void*>(localPlayer, g_state.version->localPedOffset);
    if (ped == nullptr) {
        return false;
    }

    result = {playerPool, localPlayer, ped};
    return true;
}

bool BuildLocalChatBubbleContext(chat_bubble::LocalPlayerContext& context) {
    if (g_state.version == nullptr) {
        return false;
    }

    void* const netGame = ReadGlobalObject<void>(g_state.version->refNetGameOffset);
    LocalPlayer player{};
    if (netGame == nullptr || !ReadLocalPlayer(netGame, player)
        || !CallThis<BOOL>(player.ped, g_state.version->pedIsOnScreenOffset)
        || !(CallThis<float>(player.ped, g_state.version->pedGetHealthOffset) > 0.0f)) {
        return false;
    }

    CVector headPosition{};
    CallThis<void>(
        player.ped, g_state.version->pedGetBonePositionOffset, kHeadBoneId, &headPosition);
    const float distance = CalculateDistance(headPosition, GetCameraPosition());
    context.localPlayer = player.localPlayer;
    context.id = ReadField<std::uint16_t>(player.pool, g_state.version->localPlayerIdOffset);
    context.distanceToCamera = std::isfinite(distance) ? distance : 0.0f;
    return true;
}

struct LocalDrawContext {
    LocalPlayer player{};
    void* playerTags = nullptr;
    CVector tagPosition{};
    float distanceToCamera = 0.0f;
    float health = 0.0f;
    float armour = 0.0f;
};

LocalDrawContext g_localDrawContext;
bool g_localDrawContextReady = false;

bool HasNameTagLineOfSight(const SampPlayerTagLayout& layout, const CVector& position) {
    using GetAimFn = const SampCameraAim* (__cdecl*)();
    const auto getAim = reinterpret_cast<GetAimFn>(g_state.sampBase + layout.getAimRva);
    const SampCameraAim* const aim = getAim();
    if (aim == nullptr) {
        return false;
    }

    using ScriptCommandFn = int (__cdecl*)(const SampScriptCommand*, ...);
    const auto scriptCommand =
        reinterpret_cast<ScriptCommandFn>(g_state.sampBase + layout.scriptCommandRva);
    return scriptCommand(&kIsLineOfSightClear,
        position.x, position.y, position.z, aim->source.x, aim->source.y, aim->source.z,
        1, 0, 0, 1, 0) != 0;
}

bool TryGetRcTagPosition(
    void* netGame, const LocalPlayer& player, const SampPlayerTagLayout& layout,
    CVector& position) {
    if (!ReadField<BOOL>(player.localPlayer, layout.localRcModeOffset)) {
        return false;
    }

    void* const vehiclePool = CallThis<void*>(netGame, layout.getVehiclePoolRva);
    if (vehiclePool == nullptr) {
        return false;
    }

    const auto vehicleId = ReadField<std::uint16_t>(
        player.localPlayer, layout.localActiveOffset + 2 * sizeof(BOOL));
    void* const vehicle = CallThis<void*>(vehiclePool, layout.vehiclePoolGetRva, vehicleId);
    if (vehicle == nullptr || !CallThis<BOOL>(vehicle, layout.vehicleIsRcRva)) {
        return false;
    }

    GameMatrix matrix{};
    CallThis<void>(vehicle, layout.entityGetMatrixRva, &matrix);
    position = matrix.pos;
    return true;
}

bool BuildLocalDrawContext(LocalDrawContext& context, bool drawBars) {
    if (g_state.version == nullptr) {
        return false;
    }
    const auto& version = *g_state.version;
    const auto& layout = version.playerTag;
    void* const netGame = ReadGlobalObject<void>(version.refNetGameOffset);
    if (netGame == nullptr) {
        return false;
    }

    const void* const settings = ReadField<void*>(netGame, layout.netGameSettingsOffset);
    if (settings == nullptr || !ReadField<std::uint8_t>(settings, kNameTagsEnabledOffset)) {
        return false;
    }

    LocalPlayer player{};
    void* const playerTags = ReadGlobalObject<void>(version.refPlayerTagsOffset);
    if (playerTags == nullptr || !ReadLocalPlayer(netGame, player)
        || !ReadField<BOOL>(player.localPlayer, layout.localActiveOffset)
        || ReadField<BOOL>(player.localPlayer, layout.localActiveOffset + sizeof(BOOL))
        || ReadField<BOOL>(player.localPlayer, layout.localSpectatingOffset)) {
        return false;
    }

    const float health = CallThis<float>(player.ped, version.pedGetHealthOffset);
    if (!(health > 0.0f)) {
        return false;
    }

    const float distance = CallThis<float>(player.ped, layout.entityGetDistanceToCameraRva);
    if (!(distance <= ReadField<float>(settings, kNameTagsDrawDistanceOffset))) {
        return false;
    }

    CVector tagPosition{};
    const bool usesRcPosition = TryGetRcTagPosition(netGame, player, layout, tagPosition);
    if (!usesRcPosition) {
        if (!CallThis<BOOL>(player.ped, layout.entityDoesExistRva)) {
            return false;
        }
        CallThis<void>(player.ped, layout.pedGetTagBonePositionRva, kHeadBoneId, &tagPosition);
    }

    if (ReadField<std::uint8_t>(settings, kNameTagsLineOfSightOffset)
        && !HasNameTagLineOfSight(layout, tagPosition)) {
        return false;
    }

    float reportedHealth = 0.0f;
    float reportedArmour = 0.0f;
    if (drawBars) {
        const bool passenger = !usesRcPosition
            && CallThis<BOOL>(player.ped, layout.pedIsPassengerRva) != FALSE;
        if (g_state.drawHealthBar) {
            reportedHealth = player_tag::ToReportedVital(health, passenger);
        }
        if (g_state.drawArmorBar) {
            const float armour = CallThis<float>(player.ped, version.pedGetArmourOffset);
            reportedArmour = player_tag::ToReportedVital(armour, passenger);
        }
    }

    context = {player, playerTags, tagPosition, distance, reportedHealth, reportedArmour};
    return true;
}

const chat_bubble::OverlayCommandRule* FindOverlayCommandRule(const char* text) {
    if (text == nullptr) {
        return nullptr;
    }

    for (unsigned int i = 0; i < g_state.overlayRuleCount; ++i) {
        const chat_bubble::OverlayCommandRule& rule = g_state.overlayRules[i];
        if (rule.cmd[0] != '\0' && FirstTokenEqualsNoCase(text, rule.cmd)) {
            return &rule;
        }
    }
    return nullptr;
}

void __fastcall SendCommandDetour(void* thisPtr, void* /*edx*/, const char* text) {
    const chat_bubble::OverlayCommandRule* const overlayRule = FindOverlayCommandRule(text);
    if (!g_state.hooksOperational.load(std::memory_order_acquire)) {
        // Если rollback не смог снять SendCommand-detour, Forward=0 остаётся
        // fail-closed: локальная команда не должна внезапно уйти на сервер.
        if (overlayRule != nullptr && !overlayRule->forwardToServer) {
            return;
        }
        if (g_originalSendCommand) {
            g_originalSendCommand(thisPtr, text);
        }
        return;
    }

    if (text && StrEqualNoCase(text, g_state.toggleCommand)) {
        g_state.renderEnabled = !g_state.renderEnabled;
        return;
    }

    if (overlayRule != nullptr) {
        const char* rest = RestAfterFirstToken(text);
        chat_bubble::LocalPlayerContext bubbleContext{};
        const bool ctxOk = g_state.bubbleHooksAvailable.load(std::memory_order_acquire)
            && BuildLocalChatBubbleContext(bubbleContext);

        // Сначала штатный `SendCommand`, иначе SA:MP снова кладёт бабл (напр. /me с цветом по умолчанию)
        // в тот же слот и перезаписывает наш `Add` с `ColorN`.
        if (overlayRule->forwardToServer) {
            if (g_originalSendCommand) {
                g_originalSendCommand(thisPtr, text);
            }
        }

        if (ctxOk) {
            if (*rest == '\0') {
                chat_bubble::PushLocalPlayerBubble(bubbleContext, "", overlayRule->color, 1);
            } else {
                char bubbleText[chat_bubble::kLineMax] = {};
                chat_bubble::BuildOverlayText(
                    bubbleText, sizeof(bubbleText), *overlayRule, rest);
                chat_bubble::PushLocalPlayerBubble(
                    bubbleContext, bubbleText, overlayRule->color, g_state.chatBubbleLifeMs);
            }
        }
        return;
    }

    if (g_originalSendCommand) {
        g_originalSendCommand(thisPtr, text);
    }
}

void DrawLocalLabel(const LocalDrawContext& context) {
    const auto& version = *g_state.version;
    const auto id = ReadField<std::uint16_t>(context.player.pool, version.localPlayerIdOffset);
    if (id >= kMaxPlayerSlots) {
        return;
    }

    const auto* const name =
        CallThis<const char*>(context.player.pool, version.getNameByIdOffset, id);
    if (name == nullptr || name[0] == '\0') {
        return;
    }

    char text[320];
    _snprintf_s(text, _TRUNCATE, "%s (%u)", name, static_cast<unsigned int>(id));
    const auto color =
        CallThis<D3DCOLOR>(context.player.localPlayer, version.getLocalPlayerColorArgbOffset);

    CallThis<void>(context.playerTags, version.beginLabelOffset);
    CallThis<void>(
        context.playerTags,
        version.drawLabelOffset,
        &context.tagPosition,
        text,
        color,
        context.distanceToCamera,
        false,  // The client has no remote timeout status for its own player.
        0);
    CallThis<void>(context.playerTags, version.endLabelOffset);
}

void DrawLocalHealthBar(const LocalDrawContext& context) {
    if (!g_state.drawHealthBar && context.armour == 0.0f) {
        return;
    }

    CallThis<void>(context.playerTags, g_state.version->beginHealthBarOffset);
    g_skipLocalHealthBarHp = g_state.drawHealthBar ? 0u : 1u;
    CallThis<void>(
        context.playerTags,
        g_state.version->drawHealthBarOffset,
        &context.tagPosition,
        context.health,
        context.armour,
        context.distanceToCamera);
    g_skipLocalHealthBarHp = 0;
    CallThis<void>(context.playerTags, g_state.version->endHealthBarOffset);
}

extern "C" void __cdecl DrawLocalHealthPost() {
    g_localDrawContextReady = g_state.hooksOperational.load(std::memory_order_acquire)
        && g_state.renderEnabled && BuildLocalDrawContext(g_localDrawContext, true);
    if (g_localDrawContextReady) {
        DrawLocalHealthBar(g_localDrawContext);
    }
}

extern "C" void __cdecl DrawLocalLabelPost() {
    if (!g_state.hooksOperational.load(std::memory_order_acquire) || !g_state.renderEnabled) {
        g_localDrawContextReady = false;
        return;
    }

    const bool drawBars = g_state.drawHealthBar || g_state.drawArmorBar;
    if (!g_renderLoopCallsSuppressed && drawBars) {
        // The native label call between the two hooks keeps their draw order.
        if (g_localDrawContextReady) {
            g_localDrawContextReady = false;
            DrawLocalLabel(g_localDrawContext);
        }
        return;
    }

    LocalDrawContext context{};
    if (BuildLocalDrawContext(context, drawBars)) {
        if (drawBars) {
            DrawLocalHealthBar(context);
        }
        DrawLocalLabel(context);
    }
}

extern "C" __declspec(naked) void RenderLoopHealthPostTrampoline() {
    __asm {
        pushfd
        pushad
        call DrawLocalHealthPost
        popad
        popfd
        jmp dword ptr [g_originalRenderLoopHealthPost]
    }
}

extern "C" __declspec(naked) void RenderLoopLabelPostTrampoline() {
    __asm {
        pushfd
        pushad
        call DrawLocalLabelPost
        popad
        popfd
        jmp dword ptr [g_originalRenderLoopLabelPost]
    }
}

bool DisableAndRemoveHook(void* target) {
    if (target == nullptr) {
        return true;
    }

    const MH_STATUS disableStatus = MH_DisableHook(target);
    if (disableStatus != MH_OK && disableStatus != MH_ERROR_DISABLED
        && disableStatus != MH_ERROR_NOT_CREATED) {
        return false;
    }

    const MH_STATUS removeStatus = MH_RemoveHook(target);
    return removeStatus == MH_OK || removeStatus == MH_ERROR_NOT_CREATED;
}

bool PinPluginModule() {
    HMODULE pinnedModule = nullptr;
    return GetModuleHandleExA(
               GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
               reinterpret_cast<LPCSTR>(&g_state),
               &pinnedModule)
        != FALSE;
}

bool PrepareRenderLoopPostHooks() {
    if (g_state.version == nullptr || g_state.sampModule == nullptr || g_state.sampBase == 0
        || g_renderLoopHealthPostTarget != nullptr || g_originalRenderLoopHealthPost != nullptr
        || g_renderLoopLabelPostTarget != nullptr || g_originalRenderLoopLabelPost != nullptr) {
        return false;
    }

    const auto* const dosHeader = reinterpret_cast<const IMAGE_DOS_HEADER*>(g_state.sampModule);
    const auto* const ntHeaders = reinterpret_cast<const IMAGE_NT_HEADERS32*>(
        reinterpret_cast<const std::uint8_t*>(g_state.sampModule) + dosHeader->e_lfanew);
    const std::size_t imageSize = ntHeaders->OptionalHeader.SizeOfImage;
    auto* const labelPostTarget = reinterpret_cast<std::uint8_t*>(
        g_state.sampBase + g_state.version->renderLoopPostRva);
    const void* const followingObject = reinterpret_cast<const void*>(
        g_state.sampBase + g_state.version->renderLoopFollowingObjectRva);
    const void* const followingCallTarget = reinterpret_cast<const void*>(
        g_state.sampBase + g_state.version->renderLoopFollowingCallRva);
    const bool nativeCalls = render_loop_hook::MatchesPostCallSite(
        labelPostTarget,
        reinterpret_cast<const void*>(
            g_state.sampBase + g_state.version->healthLoopOffset),
        reinterpret_cast<const void*>(
            g_state.sampBase + g_state.version->labelLoopOffset),
        followingObject,
        followingCallTarget,
        g_state.sampModule,
        imageSize);
    const bool suppressedCalls = g_state.version->version == SampVersion::R3_1
        && render_loop_hook::MatchesSuppressedPostCallSite(
            labelPostTarget,
            followingObject,
            followingCallTarget,
            g_state.sampModule,
            imageSize);
    if (!nativeCalls && !suppressedCalls) {
        return false;
    }
    g_renderLoopCallsSuppressed = suppressedCalls;

    // Второй CALL — точка между штатными health и label циклами. MinHook
    // релокирует весь E8 rel32 в trampoline; участки [post-5,post) и [post,...)
    // не пересекаются и включаются одним MH_ApplyQueued.
    void* const healthPostTarget = labelPostTarget - 5;
    if (!suppressedCalls && (g_state.drawHealthBar || g_state.drawArmorBar)) {
        if (MH_CreateHook(
                healthPostTarget,
                reinterpret_cast<void*>(&RenderLoopHealthPostTrampoline),
                &g_originalRenderLoopHealthPost)
            != MH_OK) {
            return false;
        }
        g_renderLoopHealthPostTarget = healthPostTarget;
        if (MH_QueueEnableHook(healthPostTarget) != MH_OK) {
            if (DisableAndRemoveHook(healthPostTarget)) {
                g_renderLoopHealthPostTarget = nullptr;
                g_originalRenderLoopHealthPost = nullptr;
            }
            return false;
        }
    }

    if (MH_CreateHook(
            labelPostTarget,
            reinterpret_cast<void*>(&RenderLoopLabelPostTrampoline),
            &g_originalRenderLoopLabelPost)
        != MH_OK) {
        if (g_renderLoopHealthPostTarget != nullptr) {
            if (DisableAndRemoveHook(g_renderLoopHealthPostTarget)) {
                g_renderLoopHealthPostTarget = nullptr;
                g_originalRenderLoopHealthPost = nullptr;
            }
        }
        g_originalRenderLoopLabelPost = nullptr;
        g_renderLoopCallsSuppressed = false;
        return false;
    }
    g_renderLoopLabelPostTarget = labelPostTarget;
    if (MH_QueueEnableHook(labelPostTarget) != MH_OK) {
        if (DisableAndRemoveHook(labelPostTarget)) {
            g_renderLoopLabelPostTarget = nullptr;
            g_originalRenderLoopLabelPost = nullptr;
        }
        if (g_renderLoopHealthPostTarget != nullptr) {
            if (DisableAndRemoveHook(g_renderLoopHealthPostTarget)) {
                g_renderLoopHealthPostTarget = nullptr;
                g_originalRenderLoopHealthPost = nullptr;
            }
        }
        if (g_renderLoopLabelPostTarget == nullptr
            && g_renderLoopHealthPostTarget == nullptr) {
            g_renderLoopCallsSuppressed = false;
        }
        return false;
    }

    return true;
}

bool InstallHooks() {
    if (g_state.version == nullptr || g_state.sampBase == 0) {
        return false;
    }

    chat_bubble::RuntimeConfig bubbleConfig{};
    bubbleConfig.sampBase = g_state.sampBase;
    bubbleConfig.version = g_state.version;
    bubbleConfig.mirrorOwnChatBubble = g_state.mirrorOwnChatBubble;
    bubbleConfig.lifeMs = g_state.chatBubbleLifeMs;
    bubbleConfig.overlayLinePx = g_state.overlayBubbleLinePx;
    bubbleConfig.ownChatBubbleColor = g_state.ownChatBubbleColor;
    bubbleConfig.buildLocalContext = &BuildLocalChatBubbleContext;
    bubbleConfig.stackChatBubbles = g_state.stackChatBubbles;
    bubbleConfig.stackMax = g_state.stackedChatBubbleMax;
    bubbleConfig.stackMarginPx = g_state.stackedChatBubbleMarginPx;
    chat_bubble::Configure(bubbleConfig);
    chat_bubble::SetHooksOperational(false);

    void* const sendCommandTarget =
        reinterpret_cast<void*>(g_state.sampBase + g_state.version->sendCommandOffset);
    bool sendCommandPrepared = false;
    bool bubbleHooksAvailable = true;

    const auto degradeBubbleHooks = [&]() {
        bool removed = chat_bubble::RollbackStackHooks();
        removed = chat_bubble::RollbackLocalPlayerChatHook() && removed;
        removed = chat_bubble::RollbackLocalDrawHooks() && removed;
        bubbleHooksAvailable = false;
        if (!removed) {
            // Остаточные optional-detours остаются только passthrough при
            // SetHooksOperational(false); pin исключает dangling code.
            (void)PinPluginModule();
        }
    };

    struct RollbackResult {
        bool coreRemoved = true;
        bool bubblesRemoved = true;
        bool residualPinned = true;
    };
    const auto rollback = [&]() {
        g_state.hooksOperational.store(false, std::memory_order_release);
        g_state.bubbleHooksAvailable.store(false, std::memory_order_release);
        chat_bubble::SetHooksOperational(false);
        RollbackResult result{};
        result.bubblesRemoved = chat_bubble::RollbackStackHooks();
        result.bubblesRemoved = chat_bubble::RollbackLocalPlayerChatHook()
            && result.bubblesRemoved;
        if (sendCommandPrepared) {
            if (DisableAndRemoveHook(sendCommandTarget)) {
                g_originalSendCommand = nullptr;
            } else {
                result.coreRemoved = false;
            }
        }
        if (g_renderLoopLabelPostTarget != nullptr) {
            if (DisableAndRemoveHook(g_renderLoopLabelPostTarget)) {
                g_renderLoopLabelPostTarget = nullptr;
                g_originalRenderLoopLabelPost = nullptr;
            } else {
                result.coreRemoved = false;
            }
        }
        if (g_renderLoopHealthPostTarget != nullptr) {
            if (DisableAndRemoveHook(g_renderLoopHealthPostTarget)) {
                g_renderLoopHealthPostTarget = nullptr;
                g_originalRenderLoopHealthPost = nullptr;
            } else {
                result.coreRemoved = false;
            }
        }
        if (g_renderLoopLabelPostTarget == nullptr
            && g_renderLoopHealthPostTarget == nullptr) {
            g_renderLoopCallsSuppressed = false;
        }
        result.bubblesRemoved = chat_bubble::RollbackLocalDrawHooks()
            && result.bubblesRemoved;
        result.coreRemoved = RollbackHealthBarHpGate() && result.coreRemoved;
        if (!result.coreRemoved || !result.bubblesRemoved) {
            result.residualPinned = PinPluginModule();
        }
        return result;
    };

    if (!PrepareHealthBarHpGate()) {
        rollback();
        return false;
    }

    if (chat_bubble::WantLocalDrawPatches(
            g_state.mirrorOwnChatBubble, g_state.overlayRuleCount, g_state.stackChatBubbles)) {
        if (!chat_bubble::InstallLocalDrawPatches()) {
            // Bubble-функции независимы от Nick/HP/armor. Arizona отключает
            // CChatBubble::Draw, поэтому сохраняем основной render-hook.
            degradeBubbleHooks();
        }
    }

    if (!PrepareRenderLoopPostHooks()) {
        rollback();
        return false;
    }
    const MH_STATUS sc0 = MH_CreateHook(sendCommandTarget, reinterpret_cast<void*>(&SendCommandDetour),
        reinterpret_cast<void**>(&g_originalSendCommand));
    if (sc0 != MH_OK) {
        rollback();
        return false;
    }
    sendCommandPrepared = true;
    if (MH_QueueEnableHook(sendCommandTarget) != MH_OK) {
        rollback();
        return false;
    }

    if (bubbleHooksAvailable && !chat_bubble::InstallLocalPlayerChatHook()) {
        degradeBubbleHooks();
    }

    if (bubbleHooksAvailable && !chat_bubble::InstallStackHooks()) {
        degradeBubbleHooks();
    }

    g_state.bubbleHooksAvailable.store(false, std::memory_order_release);
    g_state.hooksOperational.store(false, std::memory_order_release);
    chat_bubble::SetHooksOperational(false);
    if (MH_ApplyQueued() != MH_OK) {
        // ApplyQueued может частично включить очередь. Rollback проверяет все
        // owned targets; любой неснятый detour остаётся только passthrough.
        const RollbackResult result = rollback();
        if (result.coreRemoved && result.bubblesRemoved) {
            return false;
        }
        (void)result.residualPinned;
        return false;
    }

    chat_bubble::SetHooksOperational(bubbleHooksAvailable);
    g_state.bubbleHooksAvailable.store(bubbleHooksAvailable, std::memory_order_release);
    // Общий флаг — последний release commit-point: SendCommand/render не увидят
    // capability раньше, чем готовы все её внутренние dependency gates.
    g_state.hooksOperational.store(true, std::memory_order_release);
    return true;
}

void LoadOverlayCommands(const char* iniPath) {
    g_state.overlayRuleCount = 0;
    g_state.overlayRules = {};

    int count = GetPrivateProfileIntA(kOverlaySection, "Count", 0, iniPath);
    if (count <= 0) {
        return;
    }
    unsigned int n = static_cast<unsigned int>(count);
    if (n > chat_bubble::kOverlayMaxRules) {
        n = chat_bubble::kOverlayMaxRules;
    }

    for (unsigned int i = 1; i <= n; ++i) {
        char keyCmd[24] = {};
        char keyColor[24] = {};
        char keyFwd[24] = {};
        char keyTpl[32] = {};
        char keySplit[32] = {};
        char keyAccent[32] = {};
        _snprintf_s(keyCmd, _TRUNCATE, "Cmd%u", i);
        _snprintf_s(keyColor, _TRUNCATE, "Color%u", i);
        _snprintf_s(keyFwd, _TRUNCATE, "Forward%u", i);
        _snprintf_s(keyTpl, _TRUNCATE, "BubbleTemplate%u", i);
        _snprintf_s(keySplit, _TRUNCATE, "BubbleSplit%u", i);
        _snprintf_s(keyAccent, _TRUNCATE, "AccentColor%u", i);

        chat_bubble::OverlayCommandRule rule{};
        GetPrivateProfileStringA(kOverlaySection, keyCmd, "", rule.cmd, static_cast<DWORD>(sizeof(rule.cmd)), iniPath);
        if (rule.cmd[0] == '\0') {
            continue;
        }

        char colorBuf[96] = {};
        GetPrivateProfileStringA(
            kOverlaySection, keyColor, "", colorBuf, static_cast<DWORD>(sizeof(colorBuf)), iniPath);
        if (!chat_bubble::ParseColorString(colorBuf, &rule.color)) {
            rule.color = kFallbackLabelColor;
        }

        const int fwd = GetPrivateProfileIntA(kOverlaySection, keyFwd, 1, iniPath);
        rule.forwardToServer = (fwd != 0);

        GetPrivateProfileStringA(
            kOverlaySection,
            keyTpl,
            "",
            rule.bubbleTemplate,
            static_cast<DWORD>(sizeof(rule.bubbleTemplate)),
            iniPath);
        GetPrivateProfileStringA(
            kOverlaySection,
            keySplit,
            "",
            rule.bubbleSplit,
            static_cast<DWORD>(sizeof(rule.bubbleSplit)),
            iniPath);

        char accentBuf[96] = {};
        GetPrivateProfileStringA(
            kOverlaySection, keyAccent, "", accentBuf, static_cast<DWORD>(sizeof(accentBuf)), iniPath);
        if (accentBuf[0] != '\0' && chat_bubble::ParseColorString(accentBuf, &rule.accentColor)) {
            rule.accentColorValid = true;
        }

        g_state.overlayRules[g_state.overlayRuleCount] = rule;
        ++g_state.overlayRuleCount;
    }
}

bool BuildTagOnPlayerIniPath(const char* modulePath, char* iniPath, std::size_t capacity) {
    if (modulePath == nullptr || iniPath == nullptr || capacity == 0) {
        return false;
    }

    const char* lastSlash = nullptr;
    for (const char* p = modulePath; *p != '\0'; ++p) {
        if (*p == '\\' || *p == '/') {
            lastSlash = p;
        }
    }
    if (lastSlash == nullptr) {
        return false;
    }

    constexpr char kIniFileName[] = "tagOnPlayer.ini";
    const std::size_t directoryLength = static_cast<std::size_t>(lastSlash - modulePath) + 1u;
    if (directoryLength + sizeof(kIniFileName) > capacity) {
        return false;
    }

    std::memcpy(iniPath, modulePath, directoryLength);
    std::memcpy(iniPath + directoryLength, kIniFileName, sizeof(kIniFileName));
    return true;
}

bool TagOnPlayerIniFileExists(const char* iniPath) {
    const DWORD a = GetFileAttributesA(iniPath);
    if (a == INVALID_FILE_ATTRIBUTES) {
        return false;
    }
    return (a & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

/** Первый запуск: нет **`tagOnPlayer.ini`** — создаём файл с дефолтным содержимым (как эталонный `tagOnPlayer.ini`: CRLF). */
bool WriteDefaultTagOnPlayerIniIfAbsent(const char* iniPath) {
    if (TagOnPlayerIniFileExists(iniPath)) {
        return true;
    }
    static const char kBody[] =
        "[Settings]\r\n"
        "Command=/tagon\r\n"
        "EnabledByDefault=1\r\n"
        "DrawHealthBar=1\r\n"
        "DrawArmorBar=1\r\n"
        "MirrorOwnChatBubble=1\r\n"
        "ChatBubbleLifeMs=6000\r\n"
        "; OwnChatBubbleColor: mirror bubble for outgoing chat without leading / — same formats as ColorN "
        "(see README).\r\n"
        "OwnChatBubbleColor={FFFFFF}\r\n"
        "; OverlayBubbleLinePx: max bubble text line width (px) for overlay bubble wrap heuristic (GDI vs D3DX). "
        "Per supported samp.dll (rizin): 257 (`push 0x101` before inner DrawText); 0=off.\r\n"
        "OverlayBubbleLinePx=257\r\n"
        "; StackChatBubbles: 1 = stack recent chat bubbles above players (native CLabel draw).\r\n"
        "StackChatBubbles=0\r\n"
        "StackedChatBubbleMax=5\r\n"
        "StackedChatBubbleMarginPx=5\r\n"
        "\r\n"
        "; [OverlayCommands] ColorN: {RRGGBB}, {RRGGBBAA}, bare 6/8 hex (RRGGBB / RRGGBBAA), or signed decimal "
        "D3DCOLOR (RRGGBBAA dword).\r\n"
        "; BubbleTemplateN: placeholders [msg] full tail, [a]/[b] before/after BubbleSplitN, [c]/[d] color embeds "
        "({RRGGBB}) from ColorN / AccentColorN.\r\n"
        "; IC speech without /cmd is not matched here.\r\n"
        "[OverlayCommands]\r\n"
        "Count=3\r\n"
        "Cmd1=/me\r\n"
        "Color1={ff90ff}\r\n"
        "Forward1=1\r\n"
        "BubbleTemplate1=[c]* [a]\r\n"
        "Cmd2=/do\r\n"
        "Color2={D6A2E8}\r\n"
        "Forward2=1\r\n"
        "Cmd3=/todo\r\n"
        "Color3={FFFFFF}\r\n"
        "Forward3=1\r\n"
        "BubbleSplit3=*\r\n"
        "AccentColor3={FF99FF}\r\n"
        "BubbleTemplate3=[c][a]*[d][b]";

    HANDLE h = CreateFileA(
        iniPath,
        GENERIC_WRITE,
        FILE_SHARE_READ,
        nullptr,
        CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return GetLastError() == ERROR_FILE_EXISTS && TagOnPlayerIniFileExists(iniPath);
    }
    const DWORD n = static_cast<DWORD>(sizeof(kBody) - 1u);
    DWORD written = 0;
    const BOOL writeSucceeded = WriteFile(h, kBody, n, &written, nullptr);
    CloseHandle(h);
    if (!(writeSucceeded && written == n)) {
        DeleteFileA(iniPath);
        return false;
    }
    return true;
}

void LoadOverlayBubbleLinePxFromIni(const char* iniPath, int defaultPx) {
    int bubbleLinePx =
        GetPrivateProfileIntA(kConfigSection, kConfigKeyOverlayBubbleLinePx, defaultPx, iniPath);
    if (bubbleLinePx < 0) {
        bubbleLinePx = 0;
    }
    if (bubbleLinePx > 2048) {
        bubbleLinePx = 2048;
    }
    g_state.overlayBubbleLinePx = bubbleLinePx;
}

/** После `DetectSampVersion`: дефолт `GetPrivateProfileInt` для отсутствующего ключа — ширина из `samp.dll` для этой строки `kSupportedVersions`. */
void RefreshOverlayBubbleLinePxAfterVersionDetect() {
    if (g_state.version == nullptr || g_tagOnPlayerIniPath[0] == '\0') {
        return;
    }
    LoadOverlayBubbleLinePxFromIni(
        g_tagOnPlayerIniPath, static_cast<int>(g_state.version->sampBubbleDrawTextLinePx));
}

bool LoadConfig() {
    g_tagOnPlayerIniPath[0] = '\0';
    char modulePath[MAX_PATH] = {};
    bool found = false;

    if (g_state.pluginModule != nullptr) {
        const DWORD pathLength = GetModuleFileNameA(g_state.pluginModule, modulePath, MAX_PATH);
        found = pathLength > 0 && pathLength < MAX_PATH;
    }

    if (!found) {
        HMODULE resolvedModule = nullptr;
        if (GetModuleHandleExA(
                GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                reinterpret_cast<LPCSTR>(&LoadConfig),
                &resolvedModule)
            && resolvedModule != nullptr) {
            const DWORD pathLength = GetModuleFileNameA(resolvedModule, modulePath, MAX_PATH);
            found = pathLength > 0 && pathLength < MAX_PATH;
        }
    }

    if (!found) {
        return false;
    }

    char iniPath[MAX_PATH] = {};
    if (!BuildTagOnPlayerIniPath(modulePath, iniPath, sizeof(iniPath))) {
        return false;
    }
    std::memcpy(g_tagOnPlayerIniPath, iniPath, sizeof(g_tagOnPlayerIniPath));

    if (!WriteDefaultTagOnPlayerIniIfAbsent(iniPath)) {
        g_tagOnPlayerIniPath[0] = '\0';
        return false;
    }

    char commandBuf[64] = {};
    GetPrivateProfileStringA(kConfigSection, kConfigKeyCommand, "", commandBuf, sizeof(commandBuf), iniPath);
    if (commandBuf[0] == '\0') {
        std::memcpy(commandBuf, kDefaultCommand, sizeof(kDefaultCommand));
    }
    std::memcpy(g_state.toggleCommand, commandBuf, sizeof(g_state.toggleCommand));

    int enabled = GetPrivateProfileIntA(kConfigSection, kConfigKeyEnabled, 1, iniPath);
    g_state.renderEnabled = (enabled != 0);

    const int drawHealthBar = GetPrivateProfileIntA(kConfigSection, kConfigKeyDrawHealthBar, 1, iniPath);
    g_state.drawHealthBar = (drawHealthBar != 0);

    const int drawArmorBar = GetPrivateProfileIntA(kConfigSection, kConfigKeyDrawArmorBar, 1, iniPath);
    g_state.drawArmorBar = (drawArmorBar != 0);

    int mirror = GetPrivateProfileIntA(kConfigSection, kConfigKeyMirrorOwnChatBubble, 1, iniPath);
    g_state.mirrorOwnChatBubble = (mirror != 0);

    int life = GetPrivateProfileIntA(
        kConfigSection, kConfigKeyChatBubbleLifeMs, chat_bubble::kDefaultLifeMs, iniPath);
    if (life < 500) {
        life = 500;
    }
    if (life > 600000) {
        life = 600000;
    }
    g_state.chatBubbleLifeMs = life;

    char ownBubbleColorBuf[48] = {};
    GetPrivateProfileStringA(
        kConfigSection, kConfigKeyOwnChatBubbleColor, "", ownBubbleColorBuf, sizeof(ownBubbleColorBuf), iniPath);
    if (ownBubbleColorBuf[0] == '\0'
        || !chat_bubble::ParseColorString(ownBubbleColorBuf, &g_state.ownChatBubbleColor)) {
        g_state.ownChatBubbleColor = kFallbackLabelColor;
    }

    LoadOverlayBubbleLinePxFromIni(iniPath, chat_bubble::kDefaultOverlayLinePx);

    int stack = GetPrivateProfileIntA(kConfigSection, kConfigKeyStackChatBubbles, 0, iniPath);
    g_state.stackChatBubbles = (stack != 0);

    int stackMax = GetPrivateProfileIntA(
        kConfigSection, kConfigKeyStackedChatBubbleMax, chat_bubble::kDefaultStackMax, iniPath);
    if (stackMax < 1) {
        stackMax = 1;
    }
    if (stackMax > static_cast<int>(chat_bubble::kMaxStackedBubblesHardMax)) {
        stackMax = static_cast<int>(chat_bubble::kMaxStackedBubblesHardMax);
    }
    g_state.stackedChatBubbleMax = stackMax;

    int stackMargin = GetPrivateProfileIntA(
        kConfigSection, kConfigKeyStackedChatBubbleMarginPx, chat_bubble::kDefaultStackMarginPx, iniPath);
    if (stackMargin < 0) {
        stackMargin = 0;
    }
    if (stackMargin > 64) {
        stackMargin = 64;
    }
    g_state.stackedChatBubbleMarginPx = stackMargin;

    LoadOverlayCommands(iniPath);

    WritePrivateProfileStringA(kConfigSection, kConfigKeyCommand, g_state.toggleCommand, iniPath);
    char enabledStr[4] = {};
    _snprintf_s(enabledStr, _TRUNCATE, "%d", g_state.renderEnabled ? 1 : 0);
    WritePrivateProfileStringA(kConfigSection, kConfigKeyEnabled, enabledStr, iniPath);
    char drawHealthBarStr[4] = {};
    _snprintf_s(drawHealthBarStr, _TRUNCATE, "%d", g_state.drawHealthBar ? 1 : 0);
    WritePrivateProfileStringA(kConfigSection, kConfigKeyDrawHealthBar, drawHealthBarStr, iniPath);
    char drawArmorBarStr[4] = {};
    _snprintf_s(drawArmorBarStr, _TRUNCATE, "%d", g_state.drawArmorBar ? 1 : 0);
    WritePrivateProfileStringA(kConfigSection, kConfigKeyDrawArmorBar, drawArmorBarStr, iniPath);
    char mirrorStr[4] = {};
    _snprintf_s(mirrorStr, _TRUNCATE, "%d", g_state.mirrorOwnChatBubble ? 1 : 0);
    WritePrivateProfileStringA(kConfigSection, kConfigKeyMirrorOwnChatBubble, mirrorStr, iniPath);
    char lifeStr[16] = {};
    _snprintf_s(lifeStr, _TRUNCATE, "%d", g_state.chatBubbleLifeMs);
    WritePrivateProfileStringA(kConfigSection, kConfigKeyChatBubbleLifeMs, lifeStr, iniPath);
    char ownColorStr[20] = {};
    const D3DCOLOR oc = g_state.ownChatBubbleColor;
    const unsigned r = static_cast<unsigned>((oc >> 24) & 0xFFu);
    const unsigned g = static_cast<unsigned>((oc >> 16) & 0xFFu);
    const unsigned b = static_cast<unsigned>((oc >> 8) & 0xFFu);
    const unsigned a = static_cast<unsigned>(oc & 0xFFu);
    if (a != 0xFFu) {
        _snprintf_s(ownColorStr, _TRUNCATE, "{%02X%02X%02X%02X}", r, g, b, a);
    } else {
        _snprintf_s(ownColorStr, _TRUNCATE, "{%02X%02X%02X}", r, g, b);
    }
    WritePrivateProfileStringA(kConfigSection, kConfigKeyOwnChatBubbleColor, ownColorStr, iniPath);
    char linePxStr[16] = {};
    _snprintf_s(linePxStr, _TRUNCATE, "%d", g_state.overlayBubbleLinePx);
    WritePrivateProfileStringA(kConfigSection, kConfigKeyOverlayBubbleLinePx, linePxStr, iniPath);
    char stackStr[4] = {};
    _snprintf_s(stackStr, _TRUNCATE, "%d", g_state.stackChatBubbles ? 1 : 0);
    WritePrivateProfileStringA(kConfigSection, kConfigKeyStackChatBubbles, stackStr, iniPath);
    char stackMaxStr[8] = {};
    _snprintf_s(stackMaxStr, _TRUNCATE, "%d", g_state.stackedChatBubbleMax);
    WritePrivateProfileStringA(kConfigSection, kConfigKeyStackedChatBubbleMax, stackMaxStr, iniPath);
    char stackMarginStr[8] = {};
    _snprintf_s(stackMarginStr, _TRUNCATE, "%d", g_state.stackedChatBubbleMarginPx);
    WritePrivateProfileStringA(
        kConfigSection, kConfigKeyStackedChatBubbleMarginPx, stackMarginStr, iniPath);
    return true;
}

DWORD WINAPI InitializePlugin(void*) {
    const auto* gtaLoadState = reinterpret_cast<volatile DWORD*>(kGtaLoadStateAddress);
    while (*gtaLoadState < 9) {
        Sleep(10);
    }

    if (!LoadConfig()) {
        return 0;
    }
    const MH_STATUS initializeStatus = MH_Initialize();
    if (initializeStatus != MH_OK && initializeStatus != MH_ERROR_ALREADY_INITIALIZED) {
        return 0;
    }

    for (;;) {
        HMODULE sampModule = GetModuleHandleA("samp.dll");
        if (sampModule != nullptr) {
            g_state.sampModule = sampModule;
            g_state.sampBase = reinterpret_cast<std::uintptr_t>(sampModule);
            g_state.version = DetectSampVersion(sampModule);

            if (g_state.version == nullptr) {
                return 0;
            }

            RefreshOverlayBubbleLinePxAfterVersionDetect();

            if (!InstallHooks()) {
                return 0;
            }
            return 0;
        }

        Sleep(100);
    }
}

}  // namespace

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_state.pluginModule = module;
        DisableThreadLibraryCalls(module);

        HANDLE thread = CreateThread(nullptr, 0, &InitializePlugin, nullptr, 0, nullptr);
        if (thread != nullptr) {
            CloseHandle(thread);
        }
    } else if (reason == DLL_PROCESS_DETACH) {
        chat_bubble::Shutdown();
    }

    return TRUE;
}
