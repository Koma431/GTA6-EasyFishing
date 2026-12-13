#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

constexpr int EXPECTED_GAME_VERSION = 1794606036;

using FnScriptRegister = void (*)(HMODULE, void (*)());
using FnScriptUnregister = void (*)(HMODULE);
using FnScriptWait = void (*)(DWORD);
using KeyboardHandler = void (*)(DWORD key, WORD repeats, BYTE scanCode,
                                 BOOL isExtended, BOOL isWithAlt,
                                 BOOL wasDownBefore, BOOL isUpNow);
using FnKeyboardRegister = void (*)(KeyboardHandler);
using FnKeyboardUnregister = void (*)(KeyboardHandler);
using FnShowNotification = void (*)(const char*);
using FnLogLine = void (*)(const char*);
using FnGetGameVersion = int (*)();
using FnGetGameBase = uintptr_t (*)();

struct ViceHookApi {
    FnScriptRegister scriptRegister = nullptr;
    FnScriptUnregister scriptUnregister = nullptr;
    FnScriptWait scriptWait = nullptr;
    FnKeyboardRegister keyboardRegister = nullptr;
    FnKeyboardUnregister keyboardUnregister = nullptr;
    FnShowNotification showNotification = nullptr;
    FnLogLine logLine = nullptr;
    FnGetGameVersion getGameVersion = nullptr;
    FnGetGameBase getGameBase = nullptr;

    bool resolve() {
        HMODULE vh = GetModuleHandleW(L"ViceHook.dll");
        if (!vh) return false;
        scriptRegister = reinterpret_cast<FnScriptRegister>(GetProcAddress(vh, "scriptRegister"));
        scriptUnregister = reinterpret_cast<FnScriptUnregister>(GetProcAddress(vh, "scriptUnregister"));
        scriptWait = reinterpret_cast<FnScriptWait>(GetProcAddress(vh, "scriptWait"));
        keyboardRegister = reinterpret_cast<FnKeyboardRegister>(GetProcAddress(vh, "keyboardHandlerRegister"));
        keyboardUnregister = reinterpret_cast<FnKeyboardUnregister>(GetProcAddress(vh, "keyboardHandlerUnregister"));
        showNotification = reinterpret_cast<FnShowNotification>(GetProcAddress(vh, "showNotification"));
        logLine = reinterpret_cast<FnLogLine>(GetProcAddress(vh, "logLine"));
        getGameVersion = reinterpret_cast<FnGetGameVersion>(GetProcAddress(vh, "getGameVersion"));
        getGameBase = reinterpret_cast<FnGetGameBase>(GetProcAddress(vh, "getGameBase"));
        return scriptRegister && scriptUnregister && scriptWait &&
               getGameVersion && getGameBase;
    }
};

struct Config {
    bool enabledByDefault = true;
    DWORD toggleKey = VK_F6;
    float reelSpeedMultiplier = 2.2f;
    float fishPullMultiplier = 0.0f;
    bool noLineSnap = true;
};

struct CodePatch {
    const char* name;
    uintptr_t contextRva;
    const uint8_t* expectedContext;
    size_t contextLen;
    uintptr_t patchRva;
    const uint8_t* patchedBytes;
    size_t patchLen;
    uint8_t savedOriginal[64];
    bool verified = false;
    bool applied = false;
};

struct TunableSnapshot {
    bool captured = false;
    float fishPullPayoutMult = 1.0f;     // RVA 0x9AA2C90
    float nonStrugglePullMult = 0.0f;    // RVA 0x9AA2C74
    float reelInputMult = 1.5f;          // RVA 0x9AA2C68
    float maxDistance = 1.0f;            // RVA 0x9AA2D18
    uint32_t maxDistanceTimeMs = 500;    // RVA 0x9AA2D1C
    float tensionShakeThreshold = 0.5f;  // RVA 0x9AA2D04
    uint8_t struggleDragEnabled = 0;     // RVA 0x9AA2BE9
    uint8_t angleEscapeEnabled = 1;      // RVA 0x9AA30F8
};

// Verified RVAs for GTA VI Xbox Series v1.0.2.1 (timestamp 1794606036, ImageBase 0x140000000)
constexpr uintptr_t RVA_TUN_STRUGGLE_DRAG_BOOL = 0x9AA2BE9;
constexpr uintptr_t RVA_TUN_REEL_INPUT_MULT    = 0x9AA2C68;
constexpr uintptr_t RVA_TUN_NON_STRUGGLE_PULL  = 0x9AA2C74;
constexpr uintptr_t RVA_TUN_FISH_PULL_PAYOUT   = 0x9AA2C90;
constexpr uintptr_t RVA_TUN_TENSION_SHAKE      = 0x9AA2D04;
constexpr uintptr_t RVA_TUN_MAX_DIST           = 0x9AA2D18;
constexpr uintptr_t RVA_TUN_MAX_DIST_TIME_MS   = 0x9AA2D1C;
constexpr uintptr_t RVA_TUN_ANGLE_ESCAPE_BOOL  = 0x9AA30F8;

// Patch 1: SET_FISHING_ROD_FLAGS (0x144AA22D0) - block setting bit 1 (m_bLineBroken) while still allowing clear
const uint8_t kCtx1[] = { 0x8B, 0x50, 0x2C, 0x83, 0xE2, 0xFD, 0x8D, 0x14, 0x4A, 0x89, 0x50, 0x2C };
const uint8_t kNew1[] = { 0x90, 0x90, 0x90 };

// Patch 2: SET_FISHING_LINE_TENSION (0x144AA2480) - vmovaps xmm6,xmm1 -> vxorps xmm6,xmm6,xmm6 (always writes 0.0f)
const uint8_t kCtx2[] = { 0x48, 0x8D, 0x4C, 0x24, 0x20, 0xC5, 0xF8, 0x28, 0xF1, 0xC5, 0xF8, 0x29 };
const uint8_t kNew2[] = { 0xC5, 0xC8, 0x57, 0xF6 };

// Patch 3: CTaskFishing::State9_OnUpdate (0x142C70070) - je +0x24 -> jmp +0x24 (skip obstacle/snag escape in State 9 only)
const uint8_t kCtx3[] = { 0xE8, 0x52, 0x16, 0x00, 0x00, 0x84, 0xC0, 0x74, 0x24, 0x48, 0x89, 0xF1 };
const uint8_t kNew3[] = { 0xEB, 0x24 };

// Patch 4A & 4B: GET_FISHING_REEL_INPUT (0x144AB25F0)
// Keeps 0x4AB2640..0x4AB2647 untouched (all incoming je 0x4AB2640 targets stay intact).
// In State 9 (fish hooked), reeling in returns false/0.0f to the fishing script so script tension never builds up,
// while C++ CTaskFishing still reels normally and State 8 lure reeling remains 100% unchanged.
const uint8_t kCtx4A[] = {
    0x0F, 0xB7, 0x88, 0xC0, 0x03, 0x00, 0x00,
    0xF6, 0xC1, 0x40,
    0x75, 0x0C,
    0x84, 0xC9,
    0x78, 0x12
};
const uint8_t kNew4A[] = {
    0x0F, 0xB7, 0x88, 0xC0, 0x03, 0x00, 0x00,  // movzx ecx, word ptr [rax+3C0h]
    0x8B, 0x90, 0x08, 0x08, 0x00, 0x00,        // mov   edx, dword ptr [rax+808h]
    0xEB, 0x09,                                // jmp   +9 (to 0x4AB2648)
    0x90                                       // nop
};

const uint8_t kCtx4B[] = {
    0xC5, 0xFA, 0x10, 0x80, 0x08, 0x08, 0x00, 0x00,
    0xEB, 0x15,
    0xC5, 0xFA, 0x10, 0x80, 0x08, 0x08, 0x00, 0x00,
    0xC4, 0xE2, 0x79, 0x18, 0x0D, 0xAD, 0x48, 0x51, 0x01,
    0xC5, 0xF8, 0x57, 0xC1,
    0xB0, 0x01,
    0xC5, 0xFA, 0x11, 0x06,
    0xEB, 0xD3
};
const uint8_t kNew4B[] = {
    0xF6, 0xC1, 0x40,                          // 648: test cl, 40h (reeling in?)
    0x74, 0x11,                                // 64B: je   65E
    0x8B, 0x80, 0xD0, 0x00, 0x00, 0x00,        // 64D: mov  eax, dword ptr [rax+0D0h]
    0xC1, 0xE8, 0x12,                          // 653: shr  eax, 18
    0x24, 0x7F,                                // 656: and  al, 7Fh
    0x3C, 0x09,                                // 658: cmp  al, 9 (State 9 = Hooked)
    0x74, 0xE4,                                // 65A: je   640 (return false, 0.0f)
    0xEB, 0x0A,                                // 65C: jmp  668 (return true, +speed)
    0x84, 0xC9,                                // 65E: test cl, cl (bit 7 = paying out?)
    0x79, 0xDE,                                // 660: jns  640 (return false, 0.0f)
    0x81, 0xF2, 0x00, 0x00, 0x00, 0x80,        // 662: xor  edx, 80000000h (-speed)
    0x89, 0x16,                                // 668: mov  dword ptr [rsi], edx
    0xB0, 0x01,                                // 66A: mov  al, 1
    0xEB, 0xD4,                                // 66C: jmp  642 (epilogue)
    0x90                                       // 66E: nop
};

// Also verify untouched return-false epilogue at 0x4AB2640 before enabling Patch 4A/4B
const uint8_t kExpected4Mid[] = { 0x31, 0xC0, 0x48, 0x83, 0xC4, 0x30, 0x5E, 0xC3 };

ViceHookApi g_vh;
HMODULE g_module = nullptr;
uintptr_t g_gameBase = 0;
Config g_cfg;
TunableSnapshot g_tunables;
bool g_active = false;
bool g_initialized = false;
bool g_keyboardRegistered = false;
std::atomic<bool> g_toggleRequested{ false };
std::atomic<bool> g_shuttingDown{ false };
CRITICAL_SECTION g_lock;
bool g_lockInit = false;

CodePatch g_patches[] = {
    { "SetRodFlags_NoLineBreak", 0x4AA236D, kCtx1, sizeof(kCtx1), 0x4AA2373, kNew1, sizeof(kNew1) },
    { "SetLineTension_Zero",     0x4AA248E, kCtx2, sizeof(kCtx2), 0x4AA2493, kNew2, sizeof(kNew2) },
    { "State9_NoSnagEscape",     0x2C70069, kCtx3, sizeof(kCtx3), 0x2C70070, kNew3, sizeof(kNew3) },
    { "GetReelInput_PartA",      0x4AB2630, kCtx4A, sizeof(kCtx4A), 0x4AB2630, kNew4A, sizeof(kNew4A) },
    { "GetReelInput_PartB",      0x4AB2648, kCtx4B, sizeof(kCtx4B), 0x4AB2648, kNew4B, sizeof(kNew4B) },
};

void logMsg(const char* fmt, ...) {
    char buf[512];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    if (g_vh.logLine) {
        g_vh.logLine(buf);
    }
}

void notify(const char* text) {
    if (g_vh.showNotification) {
        g_vh.showNotification(text);
    }
}

bool getIniPath(wchar_t* outBuf, DWORD outCount) {
    if (!g_module || !outBuf || outCount < 16) return false;
    DWORD n = GetModuleFileNameW(g_module, outBuf, outCount);
    if (n == 0 || n >= outCount - 5) return false;
    wchar_t* dot = wcsrchr(outBuf, L'.');
    wchar_t* slash = wcsrchr(outBuf, L'\\');
    if (dot && (!slash || dot > slash)) {
        wcscpy_s(dot, outCount - static_cast<DWORD>(dot - outBuf), L".ini");
    } else {
        wcscat_s(outBuf, outCount, L".ini");
    }
    return true;
}

float parseIniFloat(const wchar_t* iniPath, const wchar_t* key, float fallback) {
    wchar_t buf[64]{};
    GetPrivateProfileStringW(L"EasyFishing", key, L"", buf, 64, iniPath);
    if (buf[0] == L'\0') return fallback;
    wchar_t* end = nullptr;
    float v = wcstof(buf, &end);
    if (end == buf) return fallback;
    return v;
}

DWORD parseIniKey(const wchar_t* iniPath, const wchar_t* key, DWORD fallback) {
    wchar_t buf[64]{};
    GetPrivateProfileStringW(L"EasyFishing", key, L"", buf, 64, iniPath);
    if (buf[0] == L'\0') return fallback;
    wchar_t* end = nullptr;
    unsigned long v = wcstoul(buf, &end, 0);
    if (end == buf || v == 0 || v > 0xFE) return fallback;
    return static_cast<DWORD>(v);
}

void loadConfig() {
    g_cfg = Config{};
    wchar_t iniPath[MAX_PATH]{};
    if (!getIniPath(iniPath, MAX_PATH)) return;
    if (GetFileAttributesW(iniPath) == INVALID_FILE_ATTRIBUTES) return;

    g_cfg.enabledByDefault = GetPrivateProfileIntW(L"EasyFishing", L"EnabledByDefault", 1, iniPath) != 0;
    g_cfg.toggleKey = parseIniKey(iniPath, L"ToggleKey", VK_F6);
    g_cfg.reelSpeedMultiplier = parseIniFloat(iniPath, L"ReelSpeedMultiplier", 2.2f);
    if (g_cfg.reelSpeedMultiplier < 0.2f) g_cfg.reelSpeedMultiplier = 0.2f;
    if (g_cfg.reelSpeedMultiplier > 10.0f) g_cfg.reelSpeedMultiplier = 10.0f;

    g_cfg.fishPullMultiplier = parseIniFloat(iniPath, L"FishPullMultiplier", 0.0f);
    if (g_cfg.fishPullMultiplier < 0.0f) g_cfg.fishPullMultiplier = 0.0f;
    if (g_cfg.fishPullMultiplier > 2.0f) g_cfg.fishPullMultiplier = 2.0f;

    g_cfg.noLineSnap = GetPrivateProfileIntW(L"EasyFishing", L"NoLineSnap", 1, iniPath) != 0;
}

bool writeCodeBytes(uintptr_t addr, const uint8_t* bytes, size_t len) {
    DWORD oldProt = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(addr), len, PAGE_EXECUTE_READWRITE, &oldProt)) {
        return false;
    }
    memcpy(reinterpret_cast<void*>(addr), bytes, len);
    DWORD dummy = 0;
    VirtualProtect(reinterpret_cast<void*>(addr), len, oldProt, &dummy);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(addr), len);
    return true;
}

bool verifyAllPatches() {
    bool allOk = true;
    for (auto& p : g_patches) {
        const uint8_t* ctxPtr = reinterpret_cast<const uint8_t*>(g_gameBase + p.contextRva);
        if (memcmp(ctxPtr, p.expectedContext, p.contextLen) == 0) {
            memcpy(p.savedOriginal, reinterpret_cast<const uint8_t*>(g_gameBase + p.patchRva), p.patchLen);
            p.verified = true;
        } else {
            p.verified = false;
            allOk = false;
            logMsg("[EasyFishing] WARN: byte mismatch at %s (RVA 0x%llX), skipping patch",
                   p.name, static_cast<unsigned long long>(p.contextRva));
        }
    }
    // Patch 4A and 4B are a pair and require untouched epilogue at 0x4AB2640
    const uint8_t* midPtr = reinterpret_cast<const uint8_t*>(g_gameBase + 0x4AB2640);
    if (memcmp(midPtr, kExpected4Mid, sizeof(kExpected4Mid)) != 0 ||
        !g_patches[3].verified || !g_patches[4].verified) {
        g_patches[3].verified = false;
        g_patches[4].verified = false;
        logMsg("[EasyFishing] WARN: GetReelInput pair verification failed, skipping pair");
    }
    return allOk;
}

void captureOriginalTunables() {
    if (g_tunables.captured || !g_gameBase) return;
    g_tunables.fishPullPayoutMult    = *reinterpret_cast<float*>(g_gameBase + RVA_TUN_FISH_PULL_PAYOUT);
    g_tunables.nonStrugglePullMult   = *reinterpret_cast<float*>(g_gameBase + RVA_TUN_NON_STRUGGLE_PULL);
    g_tunables.reelInputMult         = *reinterpret_cast<float*>(g_gameBase + RVA_TUN_REEL_INPUT_MULT);
    g_tunables.maxDistance           = *reinterpret_cast<float*>(g_gameBase + RVA_TUN_MAX_DIST);
    g_tunables.maxDistanceTimeMs     = *reinterpret_cast<uint32_t*>(g_gameBase + RVA_TUN_MAX_DIST_TIME_MS);
    g_tunables.tensionShakeThreshold = *reinterpret_cast<float*>(g_gameBase + RVA_TUN_TENSION_SHAKE);
    g_tunables.struggleDragEnabled   = *reinterpret_cast<uint8_t*>(g_gameBase + RVA_TUN_STRUGGLE_DRAG_BOOL);
    g_tunables.angleEscapeEnabled    = *reinterpret_cast<uint8_t*>(g_gameBase + RVA_TUN_ANGLE_ESCAPE_BOOL);
    g_tunables.captured = true;

    logMsg("[EasyFishing] original tunables: pull=%.2f reel=%.2f maxDist=%.2f maxDistMs=%u angleEscape=%u drag=%u shake=%.2f",
           g_tunables.fishPullPayoutMult, g_tunables.reelInputMult,
           g_tunables.maxDistance, g_tunables.maxDistanceTimeMs,
           static_cast<unsigned>(g_tunables.angleEscapeEnabled),
           static_cast<unsigned>(g_tunables.struggleDragEnabled),
           g_tunables.tensionShakeThreshold);
}

void applyTunablesLocked() {
    if (!g_tunables.captured || !g_gameBase) return;

    *reinterpret_cast<float*>(g_gameBase + RVA_TUN_FISH_PULL_PAYOUT) =
        g_tunables.fishPullPayoutMult * g_cfg.fishPullMultiplier;
    *reinterpret_cast<float*>(g_gameBase + RVA_TUN_NON_STRUGGLE_PULL) = 0.0f;
    *reinterpret_cast<float*>(g_gameBase + RVA_TUN_REEL_INPUT_MULT) =
        g_tunables.reelInputMult * g_cfg.reelSpeedMultiplier;
    *reinterpret_cast<uint8_t*>(g_gameBase + RVA_TUN_STRUGGLE_DRAG_BOOL) = 0;

    if (g_cfg.noLineSnap) {
        *reinterpret_cast<uint8_t*>(g_gameBase + RVA_TUN_ANGLE_ESCAPE_BOOL) = 0;
        *reinterpret_cast<float*>(g_gameBase + RVA_TUN_MAX_DIST) = 9999.0f;
        *reinterpret_cast<uint32_t*>(g_gameBase + RVA_TUN_MAX_DIST_TIME_MS) = 9999999u;
        *reinterpret_cast<float*>(g_gameBase + RVA_TUN_TENSION_SHAKE) = 99.0f;
    }
}

void restoreTunablesLocked() {
    if (!g_tunables.captured || !g_gameBase) return;
    *reinterpret_cast<float*>(g_gameBase + RVA_TUN_FISH_PULL_PAYOUT)    = g_tunables.fishPullPayoutMult;
    *reinterpret_cast<float*>(g_gameBase + RVA_TUN_NON_STRUGGLE_PULL)   = g_tunables.nonStrugglePullMult;
    *reinterpret_cast<float*>(g_gameBase + RVA_TUN_REEL_INPUT_MULT)     = g_tunables.reelInputMult;
    *reinterpret_cast<float*>(g_gameBase + RVA_TUN_MAX_DIST)            = g_tunables.maxDistance;
    *reinterpret_cast<uint32_t*>(g_gameBase + RVA_TUN_MAX_DIST_TIME_MS) = g_tunables.maxDistanceTimeMs;
    *reinterpret_cast<float*>(g_gameBase + RVA_TUN_TENSION_SHAKE)       = g_tunables.tensionShakeThreshold;
    *reinterpret_cast<uint8_t*>(g_gameBase + RVA_TUN_STRUGGLE_DRAG_BOOL)= g_tunables.struggleDragEnabled;
    *reinterpret_cast<uint8_t*>(g_gameBase + RVA_TUN_ANGLE_ESCAPE_BOOL) = g_tunables.angleEscapeEnabled;
}

void enableEasyFishing() {
    EnterCriticalSection(&g_lock);
    if (!g_initialized || !g_gameBase) {
        LeaveCriticalSection(&g_lock);
        return;
    }

    if (g_cfg.noLineSnap) {
        // Apply PartB before PartA so PartA never jumps into unpatched PartB
        const int order[] = { 0, 1, 2, 4, 3 };
        for (int idx : order) {
            auto& p = g_patches[idx];
            if (p.verified && !p.applied) {
                if (writeCodeBytes(g_gameBase + p.patchRva, p.patchedBytes, p.patchLen)) {
                    p.applied = true;
                } else {
                    logMsg("[EasyFishing] ERROR: VirtualProtect failed for %s", p.name);
                }
            }
        }
    }

    applyTunablesLocked();
    g_active = true;
    LeaveCriticalSection(&g_lock);
}

void disableEasyFishing() {
    EnterCriticalSection(&g_lock);
    if (!g_gameBase) {
        LeaveCriticalSection(&g_lock);
        return;
    }

    // Restore PartA before PartB so execution returns cleanly to original layout
    const int order[] = { 3, 4, 2, 1, 0 };
    for (int idx : order) {
        auto& p = g_patches[idx];
        if (p.applied) {
            writeCodeBytes(g_gameBase + p.patchRva, p.savedOriginal, p.patchLen);
            p.applied = false;
        }
    }

    restoreTunablesLocked();
    g_active = false;
    LeaveCriticalSection(&g_lock);
}

void onKeyboardMessage(DWORD key, WORD /*repeats*/, BYTE /*scanCode*/,
                       BOOL /*isExtended*/, BOOL /*isWithAlt*/,
                       BOOL wasDownBefore, BOOL isUpNow) {
    if (!isUpNow && !wasDownBefore && key == g_cfg.toggleKey) {
        g_toggleRequested.store(true, std::memory_order_release);
    }
}

void scriptMain() {
    loadConfig();

    int ver = g_vh.getGameVersion();
    g_gameBase = g_vh.getGameBase();

    logMsg("[EasyFishing] loaded (gameVersion=%d, gameBase=0x%llX, toggleKey=0x%X, reel=%.2fx, pull=%.2fx, noSnap=%d)",
           ver, static_cast<unsigned long long>(g_gameBase),
           static_cast<unsigned>(g_cfg.toggleKey),
           g_cfg.reelSpeedMultiplier, g_cfg.fishPullMultiplier,
           g_cfg.noLineSnap ? 1 : 0);

    if (ver != EXPECTED_GAME_VERSION || g_gameBase == 0) {
        logMsg("[EasyFishing] unsupported build (expected version %d), mod inactive", EXPECTED_GAME_VERSION);
        notify("EasyFishing: unsupported game version");
        while (!g_shuttingDown.load(std::memory_order_acquire)) {
            g_vh.scriptWait(500);
        }
        return;
    }

    // Wait briefly until CTaskFishing::sm_Tunables has been initialized
    for (int tries = 0; tries < 200 && !g_shuttingDown.load(std::memory_order_acquire); ++tries) {
        float reelVal = *reinterpret_cast<float*>(g_gameBase + RVA_TUN_REEL_INPUT_MULT);
        if (reelVal > 0.01f && reelVal < 100.0f) break;
        g_vh.scriptWait(100);
    }

    EnterCriticalSection(&g_lock);
    verifyAllPatches();
    captureOriginalTunables();
    g_initialized = true;
    LeaveCriticalSection(&g_lock);

    int verifiedCount = 0;
    for (const auto& p : g_patches) {
        if (p.verified) ++verifiedCount;
    }
    logMsg("[EasyFishing] verified %d/5 code patches", verifiedCount);

    if (g_cfg.enabledByDefault) {
        enableEasyFishing();
        logMsg("[EasyFishing] enabled on startup");
        notify("EasyFishing: ON (F6 toggle)");
    }

    while (!g_shuttingDown.load(std::memory_order_acquire)) {
        if (g_toggleRequested.exchange(false, std::memory_order_acq_rel)) {
            if (g_active) {
                disableEasyFishing();
                logMsg("[EasyFishing] toggled OFF");
                notify("EasyFishing: OFF (Vanilla)");
            } else {
                loadConfig();
                enableEasyFishing();
                char msg[96];
                snprintf(msg, sizeof(msg), "EasyFishing: ON (Reel %.1fx)", g_cfg.reelSpeedMultiplier);
                logMsg("[EasyFishing] toggled ON (reel=%.2fx, pull=%.2fx, noSnap=%d)",
                       g_cfg.reelSpeedMultiplier, g_cfg.fishPullMultiplier, g_cfg.noLineSnap ? 1 : 0);
                notify(msg);
            }
        }

        // Re-assert tunables if the game reloads metadata after a save load
        if (g_active && g_tunables.captured) {
            float desiredReel = g_tunables.reelInputMult * g_cfg.reelSpeedMultiplier;
            float currentReel = *reinterpret_cast<float*>(g_gameBase + RVA_TUN_REEL_INPUT_MULT);
            if (currentReel != desiredReel) {
                EnterCriticalSection(&g_lock);
                if (g_active) applyTunablesLocked();
                LeaveCriticalSection(&g_lock);
            }
        }

        g_vh.scriptWait(100);
    }
}

} // namespace

BOOL WINAPI DllMain(HMODULE hModule, DWORD reason, LPVOID reserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_module = hModule;
        DisableThreadLibraryCalls(hModule);
        InitializeCriticalSection(&g_lock);
        g_lockInit = true;
        if (g_vh.resolve()) {
            if (g_vh.keyboardRegister) {
                g_vh.keyboardRegister(onKeyboardMessage);
                g_keyboardRegistered = true;
            }
            g_vh.scriptRegister(hModule, scriptMain);
        }
    } else if (reason == DLL_PROCESS_DETACH) {
        g_shuttingDown.store(true, std::memory_order_release);
        if (reserved == nullptr) {
            if (g_keyboardRegistered && g_vh.keyboardUnregister) {
                g_vh.keyboardUnregister(onKeyboardMessage);
                g_keyboardRegistered = false;
            }
            if (g_vh.scriptUnregister) {
                g_vh.scriptUnregister(hModule);
            }
            if (g_lockInit) {
                disableEasyFishing();
                DeleteCriticalSection(&g_lock);
                g_lockInit = false;
            }
        }
    }
    return TRUE;
}
