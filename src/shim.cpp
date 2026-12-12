// gta6-custom-radio.asi — VODKA/ViceHook native host for the YT Playlist Radio core.
//
// Why this file exists
// --------------------
// yt-playlist-radio 1.1.0 (plugin build 1.3.1) is a VISE plugin: it exports
// vise_plugin_init/vise_plugin_shutdown and expects the loader to call them with
// a vise_host_api_v1 table (C ABI 1.1). ViceHook is a ScriptHookV-style loader:
// it LoadLibrary()s every .asi and waits for the plugin to register a script
// itself. It never calls vise_plugin_init, so the stock .asi loads (ViceHook.log
// says "plugin ... loaded") and then does nothing: no config read, no tools.
//
// This shim implements the VISE host contract on top of ViceHook:
//   * exports nothing, DllMain only spawns a bootstrap thread
//   * waits for ViceHook.dll, binds its ScriptHookV-style API
//   * waits until ViceHook has bound the game natives
//   * scriptRegister()s a per-frame callback (the equivalent of VISE ticks)
//   * loads the untouched original plugin as gta6-custom-radio-core.dll
//   * builds a real vise_host_api_v1 (log/tick/capability/native dispatch) and
//     calls its vise_plugin_init
//   * forwards every core log line to ViceHook.log and to a detailed file log
//
// The core derives its data folder from its own module directory plus its
// internal name ("gta6-custom-radio"), so keeping the core in mods\ makes it
// read mods\gta6-custom-radio\ exactly as VODKA expects.

#include "vise_abi.h"
#include "host_impl.h"

// hash -> number of 64-bit return slots (generated from ViceHook.dll's table).
// VISE's host, not the plugin, must fill vise_native_ctx_v1::return_count.
#include "natives_ret.inc"

#include <windows.h>
#include <cstdio>
#include <cstdarg>
#include <cstdlib>
#include <cctype>
#include <cstring>
#include <cmath>
#include <cwchar>
#include <string>
#include <atomic>

// --------------------------------------------------------------------------
// Logging
// --------------------------------------------------------------------------
static HMODULE g_self = nullptr;
static CRITICAL_SECTION g_log_cs;
static bool g_log_cs_ready = false;
static FILE *g_log = nullptr;
static wchar_t g_log_path[32768];

static void LogV(const char *fmt, va_list ap);

// Raw Win32 logger for DLL_PROCESS_DETACH: by then the CRT has already torn
// down stdio for this DLL, so FILE* must not be touched.
static void RawLog(const char *msg)
{
    if (g_log_path[0] == 0)
        return;
    SYSTEMTIME st;
    GetLocalTime(&st);
    char line[2300];
    int n = wsprintfA(line, "[%02d:%02d:%02d.%03d] [VODKA] %s\r\n",
                      st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, msg);
    (void)n;

    wchar_t fallback[32768];
    wcscpy_s(fallback, g_log_path);
    wchar_t *slash = wcsrchr(fallback, L'\\');
    if (slash)
        wcscpy_s(slash + 1, (size_t)(fallback + 32768 - (slash + 1)),
                 L"gta6-custom-radio-vodka-shutdown.log");

    const wchar_t *paths[2] = {g_log_path, fallback};
    for (int i = 0; i < 2; ++i) {
        HANDLE h = CreateFileW(paths[i], GENERIC_WRITE,
                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE)
            continue;
        SetFilePointer(h, 0, nullptr, FILE_END);
        DWORD written = 0;
        WriteFile(h, line, (DWORD)lstrlenA(line), &written, nullptr);
        CloseHandle(h);
        return;
    }
}

static void Log(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    LogV(fmt, ap);
    va_end(ap);
}

static void LogV(const char *fmt, va_list ap)
{
    char msg[2048];
    _vsnprintf_s(msg, sizeof(msg), _TRUNCATE, fmt, ap);

    char line[2300];
    SYSTEMTIME st;
    GetLocalTime(&st);
    _snprintf_s(line, sizeof(line), _TRUNCATE, "[%02d:%02d:%02d.%03d] [VODKA] %s",
                st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, msg);

    if (g_log_cs_ready)
        EnterCriticalSection(&g_log_cs);
    if (g_log) {
        fprintf(g_log, "%s\n", line);
        fflush(g_log);
    }
    if (g_log_cs_ready)
        LeaveCriticalSection(&g_log_cs);

    OutputDebugStringA(line);
    OutputDebugStringA("\n");
}

// ViceHook's logLine(const char*) formats with "%s", so forwarding is safe.
typedef void (__cdecl *FnLogLine)(const char *);
static FnLogLine p_logLine = nullptr;
static volatile long g_custom_on = 0;

static void HookLog(const char *fmt, ...)
{
    char msg[2048];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(msg, sizeof(msg), _TRUNCATE, fmt, ap);
    va_end(ap);
    if (p_logLine)
        p_logLine(msg);
}

// Log sink handed to the VISE host: core lines go to our file and to ViceHook.log.
static void CoreLogSink(int level, const char *text, void *)
{
    (void)level;
    if (strstr(text, "Custom radio ON"))
        g_custom_on = 1;
    else if (strstr(text, "Custom radio OFF"))
        g_custom_on = 0;
    Log("core: %s", text);
    if (p_logLine)
        p_logLine(text);
}

// --------------------------------------------------------------------------
// Winsock-free path helpers
// --------------------------------------------------------------------------
static std::wstring ModulePath(HMODULE mod)
{
    wchar_t buf[32768];
    DWORD n = GetModuleFileNameW(mod, buf, (DWORD)(sizeof(buf) / sizeof(buf[0])));
    return std::wstring(buf, n);
}

static std::wstring DirOf(const std::wstring &path)
{
    size_t i = path.find_last_of(L"\\/");
    return i == std::wstring::npos ? std::wstring(L".") : path.substr(0, i);
}

static bool PathExists(const std::wstring &path)
{
    return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

static bool DirExists(const std::wstring &path)
{
    DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

static bool EnsureDir(const std::wstring &path)
{
    if (DirExists(path))
        return true;
    std::wstring cur;
    for (size_t i = 0; i < path.size(); ++i) {
        cur.push_back(path[i]);
        if (path[i] == L'\\' || path[i] == L'/') {
            if (cur.size() > 1 && cur.back() == L'\\' && cur[cur.size() - 2] == L':')
                continue; // "C:\"
            CreateDirectoryW(cur.c_str(), nullptr);
        }
    }
    CreateDirectoryW(path.c_str(), nullptr);
    return DirExists(path);
}

static unsigned long long FileSize(const std::wstring &path)
{
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad))
        return 0;
    return ((unsigned long long)fad.nFileSizeHigh << 32) | fad.nFileSizeLow;
}

// Very small INI lookup used only for diagnostics (the core parses the real one).
static std::string IniGet(const std::wstring &ini, const char *key)
{
    FILE *f = nullptr;
    if (_wfopen_s(&f, ini.c_str(), L"rb") != 0 || !f)
        return std::string();
    std::string out;
    char line[1024];
    size_t klen = strlen(key);
    while (fgets(line, sizeof(line), f)) {
        char *p = line;
        while (*p == ' ' || *p == '\t') ++p;
        if (*p == ';' || *p == '#') continue;
        if (_strnicmp(p, key, klen) == 0) {
            char *eq = strchr(p, '=');
            if (eq) {
                ++eq;
                while (*eq == ' ' || *eq == '\t') ++eq;
                char *end = eq + strlen(eq);
                while (end > eq && (end[-1] == '\r' || end[-1] == '\n' || end[-1] == ' '))
                    --end;
                out.assign(eq, end);
                break;
            }
        }
    }
    fclose(f);
    return out;
}

// Key name -> virtual-key code, mirroring the core's radio.ini syntax.
static int VkFromName(const char *s)
{
    if (!s || !*s)
        return 0;
    char up[32];
    size_t n = 0;
    for (; s[n] && n < 31; ++n)
        up[n] = (char)toupper((unsigned char)s[n]);
    up[n] = 0;
    while (n > 0 && up[n - 1] == ' ')
        up[--n] = 0;

    if (up[0] == 'F' && up[1] >= '1' && up[1] <= '9') {
        int f = atoi(up + 1);
        if (f >= 1 && f <= 12)
            return 0x6F + f;
    }
    if (n == 1) {
        char c = up[0];
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))
            return c;
        if (c == '[')
            return VK_OEM_4;
        if (c == ']')
            return VK_OEM_6;
        if (c == ',')
            return VK_OEM_COMMA;
        if (c == '.')
            return VK_OEM_PERIOD;
        if (c == '-')
            return VK_OEM_MINUS;
        if (c == '=')
            return VK_OEM_PLUS;
    }
    struct { const char *n; int vk; } map[] = {
        {"END", VK_END}, {"HOME", VK_HOME}, {"PGUP", VK_PRIOR}, {"PAGEUP", VK_PRIOR},
        {"PGDN", VK_NEXT}, {"PAGEDOWN", VK_NEXT}, {"INSERT", VK_INSERT}, {"DELETE", VK_DELETE},
        {"PAUSE", VK_PAUSE}, {"NUMPLUS", VK_ADD}, {"NUMMINUS", VK_SUBTRACT},
        {"SPACE", VK_SPACE}, {"TAB", VK_TAB}, {"ENTER", VK_RETURN}, {"ESC", VK_ESCAPE},
        {"ESCAPE", VK_ESCAPE}, {"BACKSPACE", VK_BACK}, {"UP", VK_UP}, {"DOWN", VK_DOWN},
        {"LEFT", VK_LEFT}, {"RIGHT", VK_RIGHT}, {"LSHIFT", VK_LSHIFT}, {"RSHIFT", VK_RSHIFT},
        {"LCTRL", VK_LCONTROL}, {"RCTRL", VK_RCONTROL}, {"LALT", VK_LMENU}, {"RALT", VK_RMENU},
    };
    for (const auto &m : map)
        if (strcmp(up, m.n) == 0)
            return m.vk;
    if (up[0] == '0' && (up[1] == 'X' || up[1] == 'x'))
        return (int)strtol(up + 2, nullptr, 16);
    return 0;
}

// --------------------------------------------------------------------------
// ViceHook API
// --------------------------------------------------------------------------
typedef void (__cdecl *FnScriptRegister)(HMODULE, void (*)());
typedef void (__cdecl *FnScriptUnregister)(HMODULE);
typedef void (__cdecl *FnScriptWait)(uint32_t);
typedef void (__cdecl *FnNativeInit)(uint64_t);
typedef void (__cdecl *FnNativePush64)(uint64_t);
typedef uint64_t *(__cdecl *FnNativeCall)();
typedef bool (__cdecl *FnNativeExists)(uint64_t);
typedef int64_t (__cdecl *FnGetGameVersion)();
typedef uint64_t (__cdecl *FnGetGameBase)();
typedef int (__cdecl *FnGetHookVersion)();
typedef void (__cdecl *FnShowNotification)(const char *);

static FnScriptRegister p_scriptRegister = nullptr;
static FnScriptWait p_scriptWait = nullptr;
static FnScriptUnregister p_scriptUnregister = nullptr;
static FnNativeInit p_nativeInit = nullptr;
static FnNativePush64 p_nativePush64 = nullptr;
static FnNativeCall p_nativeCall = nullptr;
static FnNativeExists p_nativeExists = nullptr;
static FnGetGameVersion p_getGameVersion = nullptr;
static FnGetGameBase p_getGameBase = nullptr;
static FnGetHookVersion p_getHookVersion = nullptr;
static FnShowNotification p_showNotification = nullptr;

static CRITICAL_SECTION g_native_cs;
static bool g_native_cs_ready = false;
static std::atomic<unsigned long long> g_native_calls{0};

// Vehicle/radio state observed through the plugin's own native calls, used to
// keep the engine running when the player gets out (the game kills the engine
// on exit, which also kills the radio).
static uint64_t g_veh_handle[2] = {0, 0};
static uint64_t g_ped_handle[2] = {0, 0};
static long g_in_vehicle = 0;
static long g_radio_on = 0;
static volatile unsigned long long g_radio_on_ms = 0;
static bool g_radio_seen = false;
static bool g_keep_engine = true;
static bool g_engine_on = false;
static int g_engine_key_vk = 'L';

// Vehicle (game) radio volume, 0..1, adjusted with key_game_vol_up/down.
static float g_game_vol = 1.0f;
static float g_vol_step = 0.05f;
static int g_game_vol_up_vk = 0;
static int g_game_vol_down_vk = 0;
// Custom volume keys (9/0). When Custom is OFF they are hidden from the core
// and used by the shim for the vehicle radio instead.
static int g_key_vol_up_vk = '9';
static int g_key_vol_down_vk = '0';

static SHORT (WINAPI *g_real_GetAsyncKeyState)(int) = nullptr;

static SHORT WINAPI Hook_GetAsyncKeyState(int vk)
{
    SHORT r = g_real_GetAsyncKeyState ? g_real_GetAsyncKeyState(vk) : 0;
    if (!g_custom_on && (vk == g_key_vol_up_vk || vk == g_key_vol_down_vk))
        return 0; // let the shim drive the vehicle radio volume instead
    return r;
}

// Patch the core's USER32!GetAsyncKeyState import so it does not also change
// Custom's volume while the game radio is the audible source.
static void HookCoreKeyboard(HMODULE core)
{
    auto *dos = (IMAGE_DOS_HEADER *)core;
    auto *nt = (IMAGE_NT_HEADERS64 *)((BYTE *)core + dos->e_lfanew);
    auto &dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress)
        return;
    int hooked = 0;
    auto *imp = (IMAGE_IMPORT_DESCRIPTOR *)((BYTE *)core + dir.VirtualAddress);
    for (; imp->Name; ++imp) {
        const char *dll = (const char *)((BYTE *)core + imp->Name);
        if (_stricmp(dll, "USER32.dll") != 0)
            continue;
        DWORD rva = imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk;
        auto *thunk = (IMAGE_THUNK_DATA64 *)((BYTE *)core + rva);
        auto *iat = (IMAGE_THUNK_DATA64 *)((BYTE *)core + imp->FirstThunk);
        for (; thunk->u1.Function; ++thunk, ++iat) {
            if (thunk->u1.Ordinal & IMAGE_ORDINAL_FLAG64)
                continue;
            auto *byName = (IMAGE_IMPORT_BY_NAME *)((BYTE *)core + thunk->u1.AddressOfData);
            if (strcmp((const char *)byName->Name, "GetAsyncKeyState") != 0)
                continue;
            g_real_GetAsyncKeyState = (SHORT (WINAPI *)(int))iat->u1.Function;
            DWORD oldProtect = 0;
            if (VirtualProtect(iat, sizeof(void *), PAGE_READWRITE, &oldProtect)) {
                iat->u1.Function = (ULONGLONG)&Hook_GetAsyncKeyState;
                VirtualProtect(iat, sizeof(void *), oldProtect, &oldProtect);
                ++hooked;
            }
        }
    }
    Log("step 6g: core keyboard hook installed=%d", hooked);
}

static void NativeCallVoid(uint64_t hash, const uint64_t *args, unsigned count);
static unsigned NativeCallRet(uint64_t hash, const uint64_t *args, unsigned count,
                              uint64_t *rets, unsigned max_rets);

// _SET_ENTITY_RADIO_VOLUME(entity, volume, 0): per-vehicle radio volume.
// The native returns false while the game is unfocused or the player is not in
// the vehicle, so remember the last value that actually applied and retry.
static float g_game_vol_applied = -1.0f;
static unsigned long long g_game_vol_try_ms = 0;

static bool ApplyGameRadioVolume(bool quiet)
{
    if (!(g_veh_handle[0] | g_veh_handle[1])) {
        if (!quiet)
            Log("game-radio: no vehicle yet");
        return false;
    }
    uint64_t args[4] = {g_veh_handle[0], g_veh_handle[1], 0, 0};
    uint32_t bits = 0;
    memcpy(&bits, &g_game_vol, 4);
    args[2] = bits;
    uint64_t r[2] = {0, 0};
    NativeCallRet(0x3ABE57D595F9AD3FULL, args, 4, r, 2);
    const bool ok = r[0] != 0;
    if (ok)
        g_game_vol_applied = g_game_vol;
    if (!quiet)
        Log("game-radio: volume %d%% (%s)", (int)(g_game_vol * 100.0f + 0.5f),
            ok ? "applied" : "not applied yet; will retry");
    return ok;
}

static void AdjustGameVolume(float delta)
{
    g_game_vol += delta;
    if (g_game_vol < 0.0f)
        g_game_vol = 0.0f;
    if (g_game_vol > 1.0f)
        g_game_vol = 1.0f;
    ApplyGameRadioVolume(false);
}

// Some modes never query the radio state; if we never saw it, assume it is on
// (the user only cares about the engine when music is playing).
static bool RadioOnForEngine()
{
    if (!g_radio_seen)
        return true;
    if (!g_radio_on)
        return false;
    // The plugin queries several radio owners per tick; treat it as on if any
    // of them reported on in the last few seconds.
    return (GetTickCount64() - g_radio_on_ms) < 3000;
}

static void NativeCallVoid(uint64_t hash, const uint64_t *args, unsigned count);

static unsigned NativeCallRet(uint64_t hash, const uint64_t *args, unsigned count,
                              uint64_t *rets, unsigned max_rets)
{    if (!p_nativeInit || !p_nativePush64 || !p_nativeCall)
        return 0;
    EnterCriticalSection(&g_native_cs);
    p_nativeInit(hash);
    for (unsigned i = 0; i < count; ++i)
        p_nativePush64(args[i]);
    uint64_t *r = p_nativeCall();
    unsigned n = 0;
    if (r) {
        for (; n < max_rets; ++n)
            rets[n] = r[n];
    }
    LeaveCriticalSection(&g_native_cs);
    return n;
}

static bool EntityCoords(const uint64_t h[2], float out[3])
{
    if (!(h[0] | h[1]))
        return false;
    const uint64_t args[3] = {h[0], h[1], 1};
    uint64_t r[4] = {0, 0, 0, 0};
    if (NativeCallRet(0x6C660BB25792A0F9ULL, args, 3, r, 2) < 2)
        return false;
    uint32_t xy0 = (uint32_t)r[0], xy1 = (uint32_t)(r[0] >> 32), z0 = (uint32_t)r[1];
    memcpy(&out[0], &xy0, 4);
    memcpy(&out[1], &xy1, 4);
    memcpy(&out[2], &z0, 4);
    return true;
}

// Manual engine toggle: applies to the last vehicle, in or near it.
static void ToggleEngine()
{
    if (!(g_veh_handle[0] | g_veh_handle[1])) {
        Log("engine: no vehicle to toggle yet");
        return;
    }
    const uint64_t ea[2] = {g_veh_handle[0], g_veh_handle[1]};
    uint64_t er[2] = {0, 0};
    NativeCallRet(0xD1F0E9882BD42914ULL, ea, 2, er, 2); // DOES_ENTITY_EXIST
    if (!er[0]) {
        Log("engine: the last vehicle no longer exists");
        return;
    }
    float pc[3] = {0, 0, 0}, vc[3] = {0, 0, 0};
    if ((g_ped_handle[0] | g_ped_handle[1]) && EntityCoords(g_ped_handle, pc) &&
        EntityCoords(g_veh_handle, vc)) {
        const float dx = pc[0] - vc[0], dy = pc[1] - vc[1], dz = pc[2] - vc[2];
        const float d = sqrtf(dx * dx + dy * dy + dz * dz);
        if (d > 30.0f) {
            Log("engine: vehicle too far (%.0f m)", d);
            return;
        }
    }
    const bool on = !g_engine_on;
    const uint64_t args[5] = {g_veh_handle[0], g_veh_handle[1], on ? 1u : 0u, 1, 0};
    NativeCallVoid(0x3465D18749B305EBULL, args, 5); // SET_VEHICLE_ENGINE_ON
    g_engine_on = on;
    Log("engine: manual toggle -> %s", on ? "ON" : "OFF");
}

static void NativeCallVoid(uint64_t hash, const uint64_t *args, unsigned count)
{
    if (!p_nativeInit || !p_nativePush64 || !p_nativeCall)
        return;
    EnterCriticalSection(&g_native_cs);
    p_nativeInit(hash);
    for (unsigned i = 0; i < count; ++i)
        p_nativePush64(args[i]);
    p_nativeCall();
    LeaveCriticalSection(&g_native_cs);
}

// "Leave engine running": flag the vehicle so abandoning it keeps the engine on.
static void ArmKeepEngineOn()
{
    if (!g_keep_engine || !RadioOnForEngine())
        return;
    const uint64_t args[3] = {g_veh_handle[0], g_veh_handle[1], 1};
    NativeCallVoid(0x17C5DC7CEAB64580ULL, args, 3); // SET_VEHICLE_KEEP_ENGINE_ON_WHEN_ABANDONED
}

static void ForceEngineOn()
{
    const uint64_t args[5] = {g_veh_handle[0], g_veh_handle[1], 1, 1, 0};
    NativeCallVoid(0x3465D18749B305EBULL, args, 5); // SET_VEHICLE_ENGINE_ON
}

// --------------------------------------------------------------------------
// Native return arity + tracing
// --------------------------------------------------------------------------
static unsigned ReturnSlotsFor(uint64_t hash)
{
    unsigned lo = 0, hi = kNativeRetCount;
    while (lo < hi) {
        unsigned mid = (lo + hi) / 2;
        if (kNativeRets[mid].hash < hash)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (lo < kNativeRetCount && kNativeRets[lo].hash == hash)
        return kNativeRets[lo].slots;
    return 1; // unknown: assume one value rather than none
}

struct NativeTrace {
    uint64_t hash;
    const char *name;
    uint64_t last[4];
    uint32_t last_count;
    bool seen;
    bool log_changes;
    uint64_t last_log_ms;
};
static NativeTrace g_ntrace[] = {
    {0x6471F11FF69D8A77ULL, "PLAYER_PED_ID",                    {0}, 0, false, true,  0},
    {0xE5D157829F6B52FEULL, "GET_VEHICLE_PED_IS_USING",         {0}, 0, false, true,  0},
    {0xD1F0E9882BD42914ULL, "DOES_ENTITY_EXIST",                {0}, 0, false, true,  0},
    {0x6C660BB25792A0F9ULL, "GET_ENTITY_COORDS",                {0}, 0, false, false, 0},
    {0x13D4BE90ACAD1FDAULL, "GET_FINAL_RENDERED_CAM_COORD",     {0}, 0, false, false, 0},
    {0x7A22D9359FD97A42ULL, "GET_FINAL_RENDERED_CAM_ROT",       {0}, 0, false, false, 0},
    {0x582C0998B0981713ULL, "GET_GAME_TIMER",                   {0}, 0, false, false, 0},
    {0xEB31C3C7A18DFDD6ULL, "GET_FRAME_TIME",                   {0}, 0, false, false, 0},
    {0x2D6C7D8A73506B74ULL, "_GET_ENTITY_RADIO_IS_ON",          {0}, 0, false, true,  0},
    {0x383462BD52AD0E50ULL, "_GET_ENTITY_RADIO_STATION",        {0}, 0, false, true,  0},
    {0x54A9D57ABE784094ULL, "_GET_ENTITY_TUNED_RADIO_STATION",  {0}, 0, false, true,  0},
    {0xBD161DCEA2827A85ULL, "_GET_CURRENT_TRACK_DURATION",      {0}, 0, false, true,  0},
    {0x3ABE57D595F9AD3FULL, "_0x3ABE57D595F9AD3F",              {0}, 0, false, true,  0},
    {0x8BA6C1B45C849525ULL, "_0x8BA6C1B45C849525",              {0}, 0, false, true,  0},
    {0xD33613CFE552CF8AULL, "_0xD33613CFE552CF8A",              {0}, 0, false, true,  0},
    {0xFD2745E884486216ULL, "_0xFD2745E884486216",              {0}, 0, false, true,  0},
};
static const int kNTraceCount = (int)(sizeof(g_ntrace) / sizeof(g_ntrace[0]));

static void TraceNative(uint64_t hash, const vise_native_ctx_v1 *ctx, unsigned slots)
{
    for (int i = 0; i < kNTraceCount; ++i) {
        NativeTrace &t = g_ntrace[i];
        if (t.hash != hash)
            continue;
        bool changed = !t.seen || t.last_count != slots;
        for (unsigned k = 0; k < slots && !changed; ++k)
            if (t.last[k] != ctx->returns[k])
                changed = true;
        if (!t.seen) {
            char args[128];
            int n = 0;
            args[0] = 0;
            for (uint32_t a = 0; a < ctx->arg_count && a < 4 && n < 100; ++a)
                n += _snprintf_s(args + n, sizeof(args) - n, _TRUNCATE, "%s0x%llX",
                                 a ? "," : "", (unsigned long long)ctx->args[a]);
            Log("native: %s hash=0x%016llX exists=%d argc=%u args=[%s] -> %u slot(s) [0x%llX,0x%llX]",
                t.name, (unsigned long long)hash,
                p_nativeExists ? (p_nativeExists(hash) ? 1 : 0) : -1,
                ctx->arg_count, args, slots,
                slots > 0 ? (unsigned long long)ctx->returns[0] : 0ULL,
                slots > 1 ? (unsigned long long)ctx->returns[1] : 0ULL);
            t.seen = true;
            if (hash == 0xE5D157829F6B52FEULL) {
                bool inVeh = slots > 1 && (ctx->returns[0] || ctx->returns[1]);
                Log("vehicle: %s", inVeh ? "IN VEHICLE (Custom can start)" : "on foot (no vehicle handle)");
            }
        } else if (changed && t.log_changes &&
                   GetTickCount64() - t.last_log_ms > 250) {
            Log("native: %s hash=0x%016llX -> %u slot(s) [0x%llX,0x%llX]",
                t.name, (unsigned long long)hash, slots,
                slots > 0 ? (unsigned long long)ctx->returns[0] : 0ULL,
                slots > 1 ? (unsigned long long)ctx->returns[1] : 0ULL);
            if (hash == 0xE5D157829F6B52FEULL) {
                bool inVeh = slots > 1 && (ctx->returns[0] || ctx->returns[1]);
                Log("vehicle: %s", inVeh ? "IN VEHICLE (Custom can start)" : "on foot (no vehicle handle)");
            }
            t.last_log_ms = GetTickCount64();
        }
        for (unsigned k = 0; k < slots && k < 4; ++k)
            t.last[k] = ctx->returns[k];
        t.last_count = slots;
        return;
    }
}

// VISE invoke_native -> ViceHook nativeInit/Push64/nativeCall.
static vise_status_t NativeInvoke(void *, uint64_t hash, vise_native_ctx_v1 *ctx)
{
    if (!p_nativeInit || !p_nativePush64 || !p_nativeCall || !ctx)
        return VISE_ERR_UNAVAILABLE;
    if (ctx->size < sizeof(vise_native_ctx_v1))
        return VISE_ERR_INVALID_ARG;

    unsigned slots = ReturnSlotsFor(hash);
    if (slots > VISE_NATIVE_MAX_RETURNS)
        slots = VISE_NATIVE_MAX_RETURNS;

    EnterCriticalSection(&g_native_cs);
    p_nativeInit(hash);
    uint32_t argc = ctx->arg_count;
    if (argc > VISE_NATIVE_MAX_ARGS)
        argc = VISE_NATIVE_MAX_ARGS;
    uint64_t vol_args[VISE_NATIVE_MAX_ARGS];
    const uint64_t *src = ctx->args;
    if (hash == 0x3ABE57D595F9AD3FULL && argc >= 3) {
        // The core restores the car radio with 1.0 after muting it; use the
        // user's vehicle-radio volume instead so K/J survive a Custom toggle.
        memcpy(vol_args, ctx->args, sizeof(uint64_t) * argc);
        uint32_t bits = (uint32_t)vol_args[2];
        float v = 0.0f;
        memcpy(&v, &bits, 4);
        // The core mutes the car radio when Custom takes over and restores it
        // when Custom stops: use that as the authoritative Custom on/off state.
        if (v <= 0.001f) {
            if (!g_custom_on)
                Log("custom: ON (core muted the car radio) -> 9/0 control Custom volume");
            g_custom_on = 1;
        } else if (v > 0.99f) {
            if (g_custom_on)
                Log("custom: OFF (core restored the car radio) -> 9/0 control the vehicle radio");
            g_custom_on = 0;
        }
        if (v > 0.99f) {
            uint32_t nb = 0;
            memcpy(&nb, &g_game_vol, 4);
            vol_args[2] = nb;
            src = vol_args;
        }
    }
    for (uint32_t i = 0; i < argc; ++i)
        p_nativePush64(src[i]);
    uint64_t *res = p_nativeCall();
    // The host owns return_count; the plugin only reads it back.
    ctx->return_count = slots;
    for (unsigned i = 0; i < slots; ++i)
        ctx->returns[i] = res ? res[i] : 0;
    LeaveCriticalSection(&g_native_cs);
    ++g_native_calls;

    // If the core managed to apply the volume (it also sets this native), keep
    // track of the value so a failed restore can be retried by our tick.
    if (hash == 0x3ABE57D595F9AD3FULL && res && slots >= 1 && res[0])
        g_game_vol_applied = g_game_vol;

    // Track vehicle/radio state for the "leave engine running" feature.
    if (hash == 0xE5D157829F6B52FEULL && slots >= 2) { // GET_VEHICLE_PED_IS_USING
        if (ctx->returns[0] | ctx->returns[1]) {
            g_veh_handle[0] = ctx->returns[0];
            g_veh_handle[1] = ctx->returns[1];
            g_in_vehicle = 1;
        } else {
            g_in_vehicle = 0;
        }
    } else if (hash == 0x2D6C7D8A73506B74ULL && slots >= 1) { // _GET_ENTITY_RADIO_IS_ON
        g_radio_seen = true;
        if (ctx->returns[0]) {
            g_radio_on = 1;
            g_radio_on_ms = GetTickCount64();
        }
    } else if (hash == 0x6471F11FF69D8A77ULL && slots >= 2) { // PLAYER_PED_ID
        if (ctx->returns[0] | ctx->returns[1]) {
            g_ped_handle[0] = ctx->returns[0];
            g_ped_handle[1] = ctx->returns[1];
        }
    }

    TraceNative(hash, ctx, slots);
    return VISE_OK;
}

// --------------------------------------------------------------------------
// Plugin state
// --------------------------------------------------------------------------
static ViseHost g_host;
static HMODULE g_core = nullptr;
static vise_plugin_entry_fn g_core_init = nullptr;
static vise_plugin_shutdown_fn g_core_shutdown = nullptr;
static std::atomic<bool> g_initialized{false};
static std::atomic<unsigned long long> g_ticks{0};
static std::atomic<bool> g_stopping{false};
static CRITICAL_SECTION g_tick_cs;
static std::atomic_flag g_shutdown_done = ATOMIC_FLAG_INIT;
static std::wstring g_config_dir;
static std::wstring g_tools_dir;

// --------------------------------------------------------------------------
// Shutdown: the core aborts (0xC0000409) if its worker threads are still alive
// when the process tears down, so its shutdown must run before ExitProcess.
// We hook the main module's ExitProcess/TerminateProcess imports and also
// watch the game window for destruction.
// --------------------------------------------------------------------------
static void ShutdownCoreOnce()
{
    if (g_shutdown_done.test_and_set())
        return;
    RawLog("shutdown: begin");
    EnterCriticalSection(&g_tick_cs);
    g_stopping = true;
    LeaveCriticalSection(&g_tick_cs);
    if (g_core_shutdown) {
        __try {
            g_core_shutdown(g_host.api());
            RawLog("shutdown: core retired");
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            RawLog("shutdown: core shutdown raised an exception");
        }
        g_core_shutdown = nullptr;
    }
    RawLog("shutdown: end");
}

typedef void (WINAPI *FnExitProcessApi)(UINT);
typedef BOOL (WINAPI *FnTerminateProcessApi)(HANDLE, UINT);
static FnExitProcessApi g_real_ExitProcess = nullptr;
static FnTerminateProcessApi g_real_TerminateProcess = nullptr;

static void WINAPI Hook_ExitProcess(UINT code)
{
    ShutdownCoreOnce();
    if (g_real_ExitProcess)
        g_real_ExitProcess(code);
}

static BOOL WINAPI Hook_TerminateProcess(HANDLE process, UINT code)
{
    if (process == GetCurrentProcess() || process == (HANDLE)(LONG_PTR)-1)
        ShutdownCoreOnce();
    return g_real_TerminateProcess ? g_real_TerminateProcess(process, code) : FALSE;
}

static bool PatchIatSlot(IMAGE_THUNK_DATA64 *iat, void *detour){
    DWORD oldProtect = 0;
    if (!VirtualProtect(iat, sizeof(void *), PAGE_READWRITE, &oldProtect))
        return false;
    iat->u1.Function = (ULONGLONG)detour;
    VirtualProtect(iat, sizeof(void *), oldProtect, &oldProtect);
    return true;
}

static DWORD WINAPI WindowWatchThread(LPVOID);

static void HookMainModuleExit()
{
    g_real_ExitProcess = (FnExitProcessApi)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "ExitProcess");
    g_real_TerminateProcess = (FnTerminateProcessApi)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "TerminateProcess");
    if (!g_real_ExitProcess)
        return;

    HMODULE main = GetModuleHandleW(nullptr);
    auto *dos = (IMAGE_DOS_HEADER *)main;
    auto *nt = (IMAGE_NT_HEADERS64 *)((BYTE *)main + dos->e_lfanew);
    auto &dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress)
        return;

    int hooked = 0;
    auto *imp = (IMAGE_IMPORT_DESCRIPTOR *)((BYTE *)main + dir.VirtualAddress);
    for (; imp->Name; ++imp) {
        const char *dll = (const char *)((BYTE *)main + imp->Name);
        if (_stricmp(dll, "KERNEL32.dll") != 0 && _stricmp(dll, "kernel32.dll") != 0)
            continue;
        DWORD rva = imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk;
        auto *thunk = (IMAGE_THUNK_DATA64 *)((BYTE *)main + rva);
        auto *iat = (IMAGE_THUNK_DATA64 *)((BYTE *)main + imp->FirstThunk);
        for (; thunk->u1.Function; ++thunk, ++iat) {
            if (thunk->u1.Ordinal & IMAGE_ORDINAL_FLAG64)
                continue;
            auto *byName = (IMAGE_IMPORT_BY_NAME *)((BYTE *)main + thunk->u1.AddressOfData);
            const char *fn = (const char *)byName->Name;
            if (strcmp(fn, "ExitProcess") == 0 && PatchIatSlot(iat, (void *)&Hook_ExitProcess)) {
                ++hooked;
                Log("step 3d: hooked ExitProcess in the main module (iat=%p)", (void *)iat);
            } else if (strcmp(fn, "TerminateProcess") == 0 && PatchIatSlot(iat, (void *)&Hook_TerminateProcess)) {
                ++hooked;
                Log("step 3e: hooked TerminateProcess in the main module (iat=%p)", (void *)iat);
            }
        }
    }
    Log("step 3f: exit hooks installed=%d", hooked);
    CreateThread(nullptr, 0, &WindowWatchThread, nullptr, 0, nullptr);
}

// Fallback: call shutdown as soon as the game window disappears.
static BOOL CALLBACK FindGameWindowProc(HWND hwnd, LPARAM lparam)
{
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != GetCurrentProcessId() || !IsWindowVisible(hwnd))
        return TRUE;
    wchar_t cls[128] = {};
    GetClassNameW(hwnd, cls, 128);
    if (wcscmp(cls, L"sgaWindowClass") == 0) {
        *(HWND *)lparam = hwnd;
        return FALSE;
    }
    return TRUE;
}

static DWORD WINAPI WindowWatchThread(LPVOID)
{
    HWND hwnd = nullptr;
    for (int i = 0; i < 2400 && !hwnd; ++i) {
        EnumWindows(&FindGameWindowProc, (LPARAM)&hwnd);
        if (!hwnd)
            Sleep(250);
    }
    if (!hwnd) {
        RawLog("window watch: game window not found; exit hook only");
        return 0;
    }
    Log("step 3g: watching game window %p for shutdown", (void *)hwnd);
    for (int i = 0; i < 86400 * 4; ++i) { // ~24 h at 250 ms
        if (!IsWindow(hwnd)) {
            RawLog("window watch: game window destroyed; shutting the core down");
            ShutdownCoreOnce();
            return 0;
        }
        Sleep(250);
    }
    return 0;
}

// PLAYER::PLAYER_PED_ID class of probe: a native every build has.
// GET_ACTUAL_SCREEN_RESOLUTION (GRAPHICS) = 0xB7AE79EB148BBA50 in 1.0.2.1.
static const uint64_t kProbeNativeHash = 0xB7AE79EB148BBA50ULL;

static void DiagnoseConfig()
{
    Log("step 5: config directory = %ls", g_config_dir.c_str());
    if (!DirExists(g_config_dir)) {
        bool made = EnsureDir(g_config_dir);
        Log("step 5a: config directory did NOT exist; created=%d", made ? 1 : 0);
    } else {
        Log("step 5a: config directory exists");
    }

    std::wstring ini = g_config_dir + L"\\radio.ini";
    std::wstring yt = g_config_dir + L"\\youtube.txt";
    std::wstring tools = g_config_dir + L"\\tools";
    g_tools_dir = tools;

    Log("step 5b: radio.ini exists=%d size=%llu", PathExists(ini) ? 1 : 0, FileSize(ini));
    Log("step 5c: youtube.txt exists=%d size=%llu", PathExists(yt) ? 1 : 0, FileSize(yt));

    int playlists = 0;
    if (PathExists(yt)) {
        FILE *f = nullptr;
        if (_wfopen_s(&f, yt.c_str(), L"rb") == 0 && f) {
            char line[2048];
            while (fgets(line, sizeof(line), f)) {
                char *p = line;
                while (*p == ' ' || *p == '\t') ++p;
                if (*p == '\0' || *p == '#' || *p == ';' || *p == '\r' || *p == '\n')
                    continue;
                char *eq = strchr(p, '=');
                if (!eq)
                    continue;
                *eq = '\0';
                char *name = p;
                char *url = eq + 1;
                while (*url == ' ' || *url == '\t') ++url;
                char *end = url + strlen(url);
                while (end > url && (end[-1] == '\r' || end[-1] == '\n' || end[-1] == ' '))
                    *--end = '\0';
                ++playlists;
                Log("step 5d: playlist #%d name=\"%s\" url=%s list_link=%d",
                    playlists, name, url,
                    (strstr(url, "list=") != nullptr || strstr(url, "/playlist") != nullptr) ? 1 : 0);
            }
            fclose(f);
        }
    }
    Log("step 5e: %d playlist line(s) in youtube.txt", playlists);

    std::string download = IniGet(ini, "youtube_auto_download");
    std::string update = IniGet(ini, "youtube_auto_update");
    Log("step 5f: youtube_auto_download=%s youtube_auto_update=%s",
        download.empty() ? "(default 1)" : download.c_str(),
        update.empty() ? "(default 1)" : update.c_str());

    const wchar_t *toolsNeeded[] = {L"yt-dlp.exe", L"deno.exe", L"ffmpeg.exe"};
    for (const wchar_t *t : toolsNeeded) {
        std::wstring p = tools + L"\\" + t;
        Log("step 5g: tools\\%ls present=%d size=%llu", t, PathExists(p) ? 1 : 0, FileSize(p));
    }
    Log("step 5h: tools directory exists=%d", DirExists(tools) ? 1 : 0);

    const char *keyNames[] = {"key_toggle", "key_pause", "key_next_track", "key_prev_track",
                              "key_vol_up", "key_vol_down", "key_next_source", "key_prev_source",
                              "key_shuffle"};
    for (const char *kn : keyNames) {
        std::string v = IniGet(ini, kn);
        int vk = VkFromName(v.c_str());
        Log("step 5i: %s=%s -> VK 0x%02X", kn, v.empty() ? "(empty)" : v.c_str(), vk);
        if (!v.empty() && _stricmp(v.c_str(), "none") != 0 && vk == 0)
            Log("step 5i WARNING: %s=%s is not a valid key name; ignored", kn, v.c_str());
        if (strcmp(kn, "key_vol_up") == 0)
            g_key_vol_up_vk = vk;
        else if (strcmp(kn, "key_vol_down") == 0)
            g_key_vol_down_vk = vk;
    }

    std::string keep = IniGet(ini, "vodka_keep_engine_on_exit");
    if (!keep.empty())
        g_keep_engine = (keep != "0");
    Log("step 5j: vodka_keep_engine_on_exit=%d (radio keeps playing after exit)",
        g_keep_engine ? 1 : 0);

    std::string eng = IniGet(ini, "key_engine_toggle");
    if (eng.empty())
        eng = "L";
    g_engine_key_vk = VkFromName(eng.c_str());
    if (g_engine_key_vk == 0 && _stricmp(eng.c_str(), "none") != 0)
        Log("step 5k WARNING: key_engine_toggle=%s is not a valid key name", eng.c_str());
    Log("step 5k: key_engine_toggle=%s -> VK 0x%02X", eng.c_str(), g_engine_key_vk);

    std::string gvol = IniGet(ini, "game_radio_volume");
    if (!gvol.empty()) {
        int v = atoi(gvol.c_str());
        if (v < 0) v = 0;
        if (v > 100) v = 100;
        g_game_vol = v / 100.0f;
    }
    std::string gstep = IniGet(ini, "volume_step");
    if (!gstep.empty()) {
        int s = atoi(gstep.c_str());
        if (s > 0 && s <= 50)
            g_vol_step = s / 100.0f;
    }
    std::string gup = IniGet(ini, "key_game_vol_up");
    std::string gdn = IniGet(ini, "key_game_vol_down");
    g_game_vol_up_vk = VkFromName(gup.c_str());
    g_game_vol_down_vk = VkFromName(gdn.c_str());
    Log("step 5l: game radio volume=%d%% step=%.0f%% keys up=%s(0x%02X) down=%s(0x%02X)",
        (int)(g_game_vol * 100.0f + 0.5f), g_vol_step * 100.0f,
        gup.empty() ? "(none)" : gup.c_str(), g_game_vol_up_vk,
        gdn.empty() ? "(none)" : gdn.c_str(), g_game_vol_down_vk);
}

// Runs on the first ViceHook script tick (game script thread).
static void InitializeOnce()
{
    Log("step 6: first script tick received; initializing");
    std::wstring selfPath = ModulePath(g_self);
    std::wstring selfDir = DirOf(selfPath);
    Log("step 6a: asi located at %ls", selfPath.c_str());
    DiagnoseConfig();

    std::wstring corePath = selfDir + L"\\gta6-custom-radio-core.dll";
    if (!PathExists(corePath)) {
        std::wstring alt = g_config_dir + L"\\gta6-custom-radio-core.dll";
        Log("step 6b: core not found at %ls; trying %ls", corePath.c_str(), alt.c_str());
        if (PathExists(alt)) {
            corePath = alt;
            Log("step 6b WARNING: core inside the data folder; the plugin will derive a nested "
                "data folder. Move it next to the .asi (mods\\gta6-custom-radio-core.dll).");
        }
    }

    Log("step 6c: loading core %ls", corePath.c_str());
    g_core = LoadLibraryExW(corePath.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!g_core) {
        DWORD err = GetLastError();
        Log("step 6d: FAILED LoadLibraryExW(core), GetLastError=%lu (0x%08lX)", err, err);
        if (p_showNotification)
            p_showNotification("YT Playlist Radio: no se pudo cargar gta6-custom-radio-core.dll");
        return;
    }
    wchar_t coreLoaded[32768];
    GetModuleFileNameW(g_core, coreLoaded, 32768);
    Log("step 6d: core loaded at %ls (base=%p)", coreLoaded, (void *)g_core);
    Log("step 6e: core directory = %ls (plugin data folder will be <dir>\\gta6-custom-radio)",
        DirOf(coreLoaded).c_str());

    g_core_init = (vise_plugin_entry_fn)GetProcAddress(g_core, "vise_plugin_init");
    g_core_shutdown = (vise_plugin_shutdown_fn)GetProcAddress(g_core, "vise_plugin_shutdown");
    Log("step 6f: exports vise_plugin_init=%p vise_plugin_shutdown=%p",
        (void *)g_core_init, (void *)g_core_shutdown);
    if (!g_core_init) {
        Log("step 6g: FAILED: core has no vise_plugin_init export");
        return;
    }
    HookCoreKeyboard(g_core);

    g_host.setLogSink(&CoreLogSink, nullptr);
    g_host.setNativeBackend(&NativeInvoke, nullptr);
    const vise_host_api_v1 *api = g_host.api();
    Log("step 6h: host table built at %p (size=0x%X abi=%u.%u natives=%d)",
        (void *)api, api->size, api->abi_major, api->abi_minor,
        (api->invoke_native && p_nativeCall) ? 1 : 0);

    vise_plugin_info_v1 info;
    memset(&info, 0, sizeof(info));
    Log("step 6i: calling core vise_plugin_init");
    vise_status_t st = g_core_init(api, &info);
    Log("step 6j: vise_plugin_init returned %d (%s)", (int)st, vise_status_name(st));
    if (info.name.data) {
        Log("step 6k: plugin name=%.*s version=%.*s author=%.*s",
            (int)info.name.len, info.name.data,
            (int)info.version.len, info.version.data,
            (int)info.author.len, info.author.data);
    } else {
        Log("step 6k: plugin returned no metadata");
    }

    if (st != VISE_OK) {
        Log("step 6l: FAILED: core refused to initialize under this host");
        if (p_showNotification)
            p_showNotification("YT Playlist Radio: el core rechazo la inicializacion");
        return;
    }
    Log("step 6l: core initialized; %d tick callback(s) registered", g_host.tickCallbackCount());
    Log("step 6m: initialization complete");
    if (p_showNotification)
        p_showNotification("YT Playlist Radio listo (VODKA)");
}

// --------------------------------------------------------------------------
// Per-frame callback (ViceHook script thread)
// --------------------------------------------------------------------------
// Poll the keys the mod can use, so the log shows whether VODKA delivers them
// and whether our process owns the foreground window (the core gates input on
// that exact check).
static void PollKeys()
{
    struct Watch { int vk; const char *name; };
    static const Watch kWatch[] = {
        {VK_F1, "F1"}, {VK_F2, "F2"}, {VK_F3, "F3"}, {VK_F4, "F4"},
        {VK_F5, "F5"}, {VK_F6, "F6"}, {VK_F7, "F7"}, {VK_F8, "F8"},
        {VK_F9, "F9"}, {VK_F10, "F10"}, {VK_F11, "F11"}, {VK_F12, "F12"},
        {'P', "P"}, {VK_END, "END"}, {VK_HOME, "HOME"}, {VK_OEM_4, "["},
        {VK_OEM_6, "]"}, {VK_OEM_COMMA, ","}, {VK_OEM_PERIOD, "."},
        {VK_OEM_MINUS, "-"}, {VK_OEM_PLUS, "="}, {VK_ADD, "NUM+"},
        {VK_SUBTRACT, "NUM-"}, {VK_PRIOR, "PGUP"}, {VK_NEXT, "PGDN"},
        {VK_INSERT, "INSERT"}, {VK_DELETE, "DELETE"},
    };
    static const int n = (int)(sizeof(kWatch) / sizeof(kWatch[0]));
    static bool prev[32];
    static bool primed = false;
    static bool lastFocus = false, haveFocus = false;

    HWND fg = GetForegroundWindow();
    DWORD pid = 0;
    if (fg)
        GetWindowThreadProcessId(fg, &pid);
    bool focused = pid == GetCurrentProcessId();
    if (!haveFocus || focused != lastFocus) {
        wchar_t cls[128] = {};
        if (fg)
            GetClassNameW(fg, cls, 128);
        Log("focus: foreground pid=0x%lX ours=%d focused=%d class=%ls",
            pid, focused ? 1 : 0, focused ? 1 : 0, cls);
        lastFocus = focused;
        haveFocus = true;
    }
    for (int i = 0; i < n; ++i) {
        bool down = (GetAsyncKeyState(kWatch[i].vk) & 0x8000) != 0;
        if (!primed) {
            prev[i] = down;
            continue;
        }
        if (down != prev[i]) {
            Log("key: %s (VK 0x%02X) %s focused=%d", kWatch[i].name, kWatch[i].vk,
                down ? "DOWN" : "UP", focused ? 1 : 0);
            prev[i] = down;
        }
    }
    primed = true;
}

static LARGE_INTEGER g_freq, g_prev;
static bool g_clock_ready = false;

// SEH guards: a fault inside the plugin must be logged, not kill the script
// fiber (that would silently stop every future tick, as seen in the field).
static DWORD InitGuarded()
{
    __try {
        InitializeOnce();
        return 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return GetExceptionCode();
    }
}

static DWORD DispatchGuarded(double dt)
{
    __try {
        g_host.dispatchTicks(dt);
        return 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return GetExceptionCode();
    }
}

static void TickOnce()
{
    if (!g_initialized.exchange(true)) {
        DWORD ex = InitGuarded();
        if (ex)
            Log("ERROR: exception 0x%08lX during core init; host stays alive", ex);
    }

    if (!g_clock_ready) {
        QueryPerformanceFrequency(&g_freq);
        QueryPerformanceCounter(&g_prev);
        g_clock_ready = true;
    }
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    double dt = double(now.QuadPart - g_prev.QuadPart) / double(g_freq.QuadPart);
    if (dt < 0.0) dt = 0.0;
    if (dt > 0.25) dt = 0.25;
    g_prev = now;

    EnterCriticalSection(&g_tick_cs);
    if (!g_stopping.load()) {
        DWORD ex = DispatchGuarded(dt);
        if (ex)
            Log("ERROR: exception 0x%08lX in a plugin tick; host continues", ex);
    }
    LeaveCriticalSection(&g_tick_cs);

    // Leave-engine-running: arm the flag while in a vehicle with the radio on,
    // and re-light the engine just after the player gets out.
    static bool prev_in = false;
    static unsigned long long last_arm = 0, exit_at = 0;
    static long radio_at_exit = 0;
    bool in_vehicle = g_in_vehicle != 0;
    unsigned long long now_ms = GetTickCount64();
    if (in_vehicle) {
        if (!prev_in) {
            g_engine_on = true; // you only drive with the engine running
            g_game_vol_applied = -1.0f; // apply our radio volume in this vehicle
        }
        if (!prev_in && g_keep_engine && RadioOnForEngine()) {
            ArmKeepEngineOn();
            Log("engine: keep-on-when-abandoned armed (radio on)");
            last_arm = now_ms;
        } else if (g_keep_engine && RadioOnForEngine() && now_ms - last_arm > 10000) {
            ArmKeepEngineOn();
            last_arm = now_ms;
        }
        exit_at = 0;
    } else if (prev_in) {
        g_engine_on = false; // the game switches it off when you get out
        radio_at_exit = RadioOnForEngine() ? 1 : 0;
        if (g_keep_engine && radio_at_exit)
            exit_at = now_ms + 400;
        Log("engine: player left the vehicle (radio=%ld) keeping it running=%d",
            radio_at_exit, (g_keep_engine && radio_at_exit) ? 1 : 0);
    }
    if (exit_at && now_ms >= exit_at) {
        ForceEngineOn();
        ArmKeepEngineOn();
        g_engine_on = true;
        Log("engine: engine re-lit after exit so the radio keeps playing");
        exit_at = 0;
    }
    prev_in = in_vehicle;

    unsigned long long n = ++g_ticks;
    PollKeys();

    // Manual engine toggle (works in the car or next to the last one).
    static bool engine_key_prev = false;
    if (g_engine_key_vk) {
        bool down = (GetAsyncKeyState(g_engine_key_vk) & 0x8000) != 0;
        if (down && !engine_key_prev)
            ToggleEngine();
        engine_key_prev = down;
    }

    // 9/0: Custom volume while Custom plays, vehicle radio volume otherwise.
    static bool cv_up_prev = false, cv_dn_prev = false;
    if (!g_custom_on) {
        if (g_key_vol_up_vk) {
            bool down = (GetAsyncKeyState(g_key_vol_up_vk) & 0x8000) != 0;
            if (down && !cv_up_prev)
                AdjustGameVolume(g_vol_step);
            cv_up_prev = down;
        }
        if (g_key_vol_down_vk) {
            bool down = (GetAsyncKeyState(g_key_vol_down_vk) & 0x8000) != 0;
            if (down && !cv_dn_prev)
                AdjustGameVolume(-g_vol_step);
            cv_dn_prev = down;
        }
    } else {
        cv_up_prev = (GetAsyncKeyState(g_key_vol_up_vk) & 0x8000) != 0;
        cv_dn_prev = (GetAsyncKeyState(g_key_vol_down_vk) & 0x8000) != 0;
    }

    // Vehicle (game) radio volume.
    static bool gv_up_prev = false, gv_dn_prev = false;

    // Retry the vehicle radio volume if the last apply failed (unfocused game,
    // player on foot, vehicle streamed out...).
    if (g_in_vehicle && g_game_vol_applied != g_game_vol &&
        GetTickCount64() - g_game_vol_try_ms > 500) {
        g_game_vol_try_ms = GetTickCount64();
        ApplyGameRadioVolume(true);
    }
    if (g_game_vol_up_vk) {
        bool down = (GetAsyncKeyState(g_game_vol_up_vk) & 0x8000) != 0;
        if (down && !gv_up_prev)
            AdjustGameVolume(g_vol_step);
        gv_up_prev = down;
    }
    if (g_game_vol_down_vk) {
        bool down = (GetAsyncKeyState(g_game_vol_down_vk) & 0x8000) != 0;
        if (down && !gv_dn_prev)
            AdjustGameVolume(-g_vol_step);
        gv_dn_prev = down;
    }
    if (n == 2)
        Log("step 7: script callback is live (tick %llu, dt=%.4f)", n, dt);
    if ((n % 120) == 0) {
        Log("heartbeat: tick=%llu callbacks=%d deliveries=%llu natives=%llu",
            n, g_host.tickCallbackCount(), (unsigned long long)g_host.tickDeliveries(),
            (unsigned long long)g_native_calls);
    }
}

// ViceHook follows ScriptHookV: the registered function owns a fiber and must
// stay alive, yielding once per frame with scriptWait(0). If it returns, the
// loader never calls it again (the first build only ever got one tick).
static void __cdecl ScriptMain()
{
    if (!p_scriptWait) {
        TickOnce();
        return;
    }
    while (!g_stopping.load()) {
        TickOnce();
        p_scriptWait(0);
        // If a loader ever makes scriptWait(0) a no-op, don't spin at 100% CPU.
        static LARGE_INTEGER lastYield;
        LARGE_INTEGER t;
        QueryPerformanceCounter(&t);
        if (lastYield.QuadPart && g_freq.QuadPart) {
            double ms = double(t.QuadPart - lastYield.QuadPart) * 1000.0 / double(g_freq.QuadPart);
            if (ms < 1.5)
                Sleep(1);
        }
        lastYield = t;
    }
}

// --------------------------------------------------------------------------
// Bootstrap
// --------------------------------------------------------------------------
static HMODULE WaitForViceHook(int timeout_ms)
{
    int waited = 0;
    while (waited < timeout_ms) {
        HMODULE vh = GetModuleHandleW(L"ViceHook.dll");
        if (vh)
            return vh;
        Sleep(50);
        waited += 50;
    }
    return nullptr;
}

static DWORD WINAPI BootThread(LPVOID param)
{
    (void)param;
    std::wstring selfPath = ModulePath(g_self);
    std::wstring selfDir = DirOf(selfPath);
    g_config_dir = selfDir + L"\\gta6-custom-radio";

    wchar_t cwd[32768];
    GetCurrentDirectoryW(32768, cwd);
    wchar_t exePath[32768];
    GetModuleFileNameW(nullptr, exePath, 32768);

    Log("step 0: DllMain attach, shim module=%p (VODKA host 1.2.0)", (void *)g_self);
    Log("step 1: exe=%ls", exePath);
    Log("step 1a: cwd=%ls", cwd);
    Log("step 1b: shim=%ls", selfPath.c_str());
    Log("step 1c: log=%ls", g_log_path);

    Log("step 2: waiting for ViceHook.dll (max 60 s)");
    HMODULE vh = WaitForViceHook(60000);
    if (!vh) {
        Log("step 2: FAILED: ViceHook.dll not loaded in this process");
        return 0;
    }
    Log("step 2a: ViceHook.dll at %p", (void *)vh);

    p_scriptRegister = (FnScriptRegister)GetProcAddress(vh, "scriptRegister");
    p_scriptWait = (FnScriptWait)GetProcAddress(vh, "scriptWait");
    p_scriptUnregister = (FnScriptUnregister)GetProcAddress(vh, "scriptUnregister");
    p_nativeInit = (FnNativeInit)GetProcAddress(vh, "nativeInit");
    p_nativePush64 = (FnNativePush64)GetProcAddress(vh, "nativePush64");
    p_nativeCall = (FnNativeCall)GetProcAddress(vh, "nativeCall");
    p_nativeExists = (FnNativeExists)GetProcAddress(vh, "nativeExists");
    p_getGameVersion = (FnGetGameVersion)GetProcAddress(vh, "getGameVersion");
    p_getGameBase = (FnGetGameBase)GetProcAddress(vh, "getGameBase");
    p_getHookVersion = (FnGetHookVersion)GetProcAddress(vh, "getHookVersion");
    p_showNotification = (FnShowNotification)GetProcAddress(vh, "showNotification");
    p_logLine = (FnLogLine)GetProcAddress(vh, "logLine");

    Log("step 3: API scriptRegister=%p scriptWait=%p nativeInit=%p nativePush64=%p nativeCall=%p "
        "nativeExists=%p logLine=%p",
        (void *)p_scriptRegister, (void *)p_scriptWait, (void *)p_nativeInit,
        (void *)p_nativePush64, (void *)p_nativeCall, (void *)p_nativeExists, (void *)p_logLine);
    if (p_getHookVersion)
        Log("step 3a: ViceHook version 0x%06X", p_getHookVersion());
    if (p_getGameVersion)
        Log("step 3b: game build %lld", (long long)p_getGameVersion());
    if (p_getGameBase)
        Log("step 3c: game image base 0x%llX", (unsigned long long)p_getGameBase());

    HookMainModuleExit();

    Log("step 4: checking that ViceHook has bound the game natives");
    if (!p_nativeInit || !p_nativePush64 || !p_nativeCall) {
        Log("step 4: FAILED: native dispatch exports missing");
        return 0;
    }
    if (p_nativeExists) {
        int waited = 0;
        while (waited < 60000 && !p_nativeExists(kProbeNativeHash)) {
            Sleep(100);
            waited += 100;
        }
        Log("step 4a: native probe hash 0x%016llX ready=%d after %d ms",
            (unsigned long long)kProbeNativeHash,
            p_nativeExists(kProbeNativeHash) ? 1 : 0, waited);
    } else {
        Log("step 4a: nativeExists not exported; assuming natives are ready");
    }

    if (!p_scriptRegister) {
        Log("step 4b: FAILED: ViceHook scriptRegister export missing");
        return 0;
    }
    Log("step 4c: calling scriptRegister(module=%p, ScriptMain=%p)", (void *)g_self, (void *)&ScriptMain);
    p_scriptRegister(g_self, &ScriptMain);
    Log("step 4d: scriptRegister returned; waiting for the first tick");
    return 0;
}

static void ShutdownCoreBestEffort()
{
    ShutdownCoreOnce();
}

BOOL WINAPI DllMain(HMODULE hModule, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = hModule;
        DisableThreadLibraryCalls(hModule);
        InitializeCriticalSection(&g_log_cs);
        g_log_cs_ready = true;
        InitializeCriticalSection(&g_native_cs);
        g_native_cs_ready = true;
        InitializeCriticalSection(&g_tick_cs);

        std::wstring selfDir = DirOf(ModulePath(hModule));
        std::wstring cfg = selfDir + L"\\gta6-custom-radio";
        EnsureDir(cfg);
        std::wstring logPath = cfg + L"\\gta6-custom-radio-vodka.log";
        wcsncpy_s(g_log_path, logPath.c_str(), _TRUNCATE);
        _wfopen_s(&g_log, g_log_path, L"ab");
        if (g_log) {
            SYSTEMTIME st;
            GetLocalTime(&st);
            fprintf(g_log, "\n===== session %04d-%02d-%02d %02d:%02d:%02d =====\n",
                    st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
            fflush(g_log);
        }

        HANDLE th = CreateThread(nullptr, 0, &BootThread, nullptr, 0, nullptr);
        if (th)
            CloseHandle(th);
    } else if (reason == DLL_PROCESS_DETACH) {
        // Retire the core exactly once so its worker threads stop before the
        // process goes away (the core fail-fasts on exit otherwise).
        ShutdownCoreBestEffort();
    }
    return TRUE;
}
