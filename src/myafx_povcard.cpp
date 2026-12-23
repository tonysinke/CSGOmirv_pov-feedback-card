// ============================================================================
//  myafx_povcard.dll  (v3.18) — CS:GO Legacy (32-bit, HLAE + mirv_pov, GOTV demo)
//
//  v3.2: the v3.1 function-entry detours on GetObserverMode/GetObserverTarget
//  turned out to be ineffective in this Legacy client.dll (the tiny getters
//  are inlined by LTCG: GetObserverMode's address is referenced only by the
//  vtable and has zero direct call sites).  Instead we drive the same native
//  decisions from the DATA they read: while holding (hijack && holdPresent)
//  we overwrite the POV player's real fields on every FrameStageNotify call
//    m_iObserverMode   (P+0x3388) = OBS_MODE_DEATHCAM (1)
//    m_hObserverTarget (P+0x339c) = INVALID_EHANDLE (-1)
//    m_bWasFreezeFraming(P+0x33c8)= 0
//  Effect: OnPreDataChanged computes m_bWasFreezeFraming=0 (no native hide),
//  SetUpView/CalcObserverView picks CalcDeathCamView (camera held on the
//  death spot for holdMs), cc_death fade + POST_EFFECT_DEATH_CAM apply, and
//  observer interpolation is suppressed.  When the hold ends the GOTV
//  snapshot's own values (IN_EYE + teammate target) come back and the normal
//  "spectate teammate" flow resumes.
// ============================================================================
//
//  v2 goal: make the death / kill-card experience work under HLAE `mirv_pov x`
//  in a GOTV demo the *native* way:
//    1) camera hijack  : temporarily force g_bEngineIsHLTV = 0 so that
//                        CViewRender::SetUpView() runs the local-player
//                        observer branch (CalcObserverView -> CalcDeathCamView
//                        -> CalcFreezeCamView) instead of the HLTV camera
//                        (which jumps away the instant the POV player dies).
//    2) red fade + post: with the local observer path active,
//                        ClientModeCSNormal::UpdateColorCorrectionWeights sees
//                        GetObserverMode()==OBS_MODE_DEATHCAM and the native
//                        "cc_death" colour-correction fade is applied.
//    3) card slides in : C_BasePlayer::PostDataUpdate() fires the native
//                        show_freezepanel and initialises m_flFreezeFrameStartTime,
//                        so CCSGO_HudFreezePanel::PositionPanel() animates the
//                        card downward (GetFreezeFrameInterpolant 0 -> 1).
//
//  Why v1 did not do this:
//    v1 only fired show_freezepanel/hide_freezepanel on a timer.  The card
//    popped at the top (interpolant always 1 because m_flFreezeFrameStartTime
//    was never set), the POV switched away (HLTV camera), and no death fade
//    (GetObserverMode() was never DEATHCAM).
//
//  How v2 hooks in (all client.dll offsets verified against Legacy client.dll,
//  MD5 F6A4CEFC3587F4DCA63B29394A4ED7A1, ImageBase-independent RVAs):
//    * CHLClient::FrameStageNotify() prologue writes g_bEngineIsHLTV:
//        RVA 0x262b33  A2 xx xx xx xx   mov [g_bEngineIsHLTV], al
//      We replace those 5 bytes with a call to a generated thunk that
//      duplicates the store (filtered to 0 while hijack is active) and also
//      gives us a once-per-frame game-thread tick (stage FRAME_RENDER_START).
//    * IVRenderView::GetViewEntity() (client global `render`) is wrapped so
//      that during hijack it reports the POV player's entity index (otherwise
//      SetUpView's non-HLTV branch would see viewentity != local player and
//      override the camera with some other entity).
//    * At player_death(victim==local POV) the freezecam flag is armed:
//        m_bCanShowFreezeFrameNow = 1  (normally set only by a usermessage
//        that GOTV demos do not record).  The snapshot's DEATHCAM -> FREEZECAM
//        transition then makes the native PostDataUpdate do everything.
//    * Fallback: if the snapshot never carries OBS_MODE_FREEZECAM, after
//      `fallbackShowMs` we force m_iObserverMode=2, initialise the freeze
//      fields ourselves and fire show_freezepanel.  A watchdog always restores
//      the HLTV camera.
//
//  Config: myafx_povcard.ini next to this dll
//  Log   : myafx_povcard.log next to this dll
// ============================================================================

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>

// ---------------------------------------------------------------- interfaces

typedef void* (*CreateInterfaceFn)(const char* pName, int* pReturnCode);

static inline void* VtEntry(void* obj, int byteOffset)
{
    void** vt = *(void***)obj;
    return vt[byteOffset / 4];
}

// IVEngineClient (VEngineClient014)
typedef int  (__thiscall *FnGetPlayerForUserID)(void* self, int userid); // +0x24
typedef int  (__thiscall *FnGetLocalPlayer)(void* self);                 // +0x30
typedef bool (__thiscall *FnIsHLTV)(void* self);                         // +0x174

// IGameEventManager2 (GAMEEVENTSMANAGER002, lives in engine.dll)
typedef bool  (__thiscall *FnAddListener)(void* self, void* listener, const char* name, int bServerSide); // +0x0c
typedef void* (__thiscall *FnCreateEvent)(void* self, const char* name, int bForce, int* pCookie);        // +0x1c
typedef bool  (__thiscall *FnFireEventClientSide)(void* self, void* event);                              // +0x24
typedef void  (__thiscall *FnFreeEvent)(void* self, void* event);                                        // +0x2c

// IGameEvent
typedef const char* (__thiscall *FnGetName)(void* self);                                          // +0x04
typedef int         (__thiscall *FnGetInt)(void* self, const char* key, int def);                 // +0x18
typedef const char* (__thiscall *FnGetString)(void* self, const char* key, const char* def);      // +0x24
typedef void        (__thiscall *FnSetInt)(void* self, const char* key, int value);               // +0x34

static void* g_engine   = NULL;
static void* g_eventMgr = NULL;
static BYTE* g_clientBase = NULL;

// ---------------------------------------------------------------- legacy (client.dll) RVAs

#define MYAFX_VERSION       "v3.18"
#define RVA_G_HLTV          0x5334828u  // g_bEngineIsHLTV (byte)
#define RVA_S_PLOCAL        0x52bf6d8u  // C_BasePlayer::s_pLocalPlayer[0]
#define RVA_GPGLOBALS       0xdaf8e0u   // gpGlobals*
#define RVA_G_RENDER        0x5334834u  // IVRenderView* render
#define RVA_FSN_PATCH       0x262b33u   // mov [g_bEngineIsHLTV], al inside CHLClient::FrameStageNotify
#define RVA_GETOBVMODE      0x209cb0u   // C_BasePlayer::GetObserverMode (vtable slot 0x498)
#define RVA_GETOBTARGET     0x2099a0u   // C_BasePlayer::GetObserverTarget (vtable slot 0x49c)

// C_BasePlayer object offsets (P = s_pLocalPlayer[0] = C_BasePlayer main object)
// NOTE (v3, verified against client.dll RVA 0x20a710 C_BasePlayer::PostDataUpdate):
//   In PostDataUpdate `mov edi, ecx` receives the secondary sub-object pointer and
//   `lea ebx, [edi-8]` yields the main object P  =>  edi == P + 8.
//   Every freezecam field accessed there as [edi + X] is therefore at P + X + 8.
//   (v2 mistakenly subtracted 8; e.g. m_bCanShowFreezeFrameNow was written to
//    P+0x3310 while PostDataUpdate reads [edi+0x3318] = P+0x3320, so the native
//    show_freezepanel branch never ran.)
#define P_OFF_ENTINDEX      0x64
#define P_OFF_CANSHOW       0x3320      // m_bCanShowFreezeFrameNow   ([edi+0x3318])
#define P_OFF_FREEZE_VEC    0x33b4      // m_vecFreezeFrameStart      ([edi+0x33ac])
#define P_OFF_FREEZE_TIME   0x33c0      // m_flFreezeFrameStartTime   ([edi+0x33b8])
#define P_OFF_FREEZE_DIST   0x33c4      // m_flFreezeFrameDistance    ([edi+0x33bc])
#define P_OFF_WASFREEZE     0x33c8      // m_bWasFreezeFraming        ([edi+0x33c0])
#define P_OFF_OBSMODE       0x3388      // m_iObserverMode (direct [P+0x3388] in GetObserverMode)
#define P_OFF_OBSTARGET     0x339c      // m_hObserverTarget (direct [P+0x339c] in GetObserverTarget)
#define P_OFF_DEATHTIME     0x33d4      // m_flDeathTime
#define P_OFF_ABORTED       0x35e1      // m_bAbortedFreezeFrame ([edi+0x35d9])
#define P_OFF_SENT          0x35e2      // m_bSentFreezeFrame    ([edi+0x35da] word clear)
#define P_OFF_STARTED       0x35e3      // m_bStartedFreezeFrame ([edi+0x35db] word clear)
#define P_OFF_ZOFFSET       0x35e4      // m_flFreezeZOffset     ([edi+0x35dc])
#define P_OFF_ISLOCAL       0x3634      // m_bIsLocalPlayer (main object)

#define OBS_MODE_FREEZECAM  2
#define OBS_MODE_DEATHCAM   1

// ---------------------------------------------------------------- logging

static HMODULE          g_hSelf = NULL;
static char             g_szDllPath[MAX_PATH];
static char             g_szIniPath[MAX_PATH];
static char             g_szLogPath[MAX_PATH];
static CRITICAL_SECTION g_logCs;
static volatile LONG    g_logCount = 0;

static void Log(const char* fmt, ...)
{
    if (InterlockedIncrement(&g_logCount) > 40000)
        return;
    EnterCriticalSection(&g_logCs);
    FILE* f = fopen(g_szLogPath, "a");
    if (f)
    {
        SYSTEMTIME st;
        GetLocalTime(&st);
        fprintf(f, "[%02d:%02d:%02d.%03d] ", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
        va_list ap;
        va_start(ap, fmt);
        vfprintf(f, fmt, ap);
        va_end(ap);
        fputc('\n', f);
        fclose(f);
    }
    LeaveCriticalSection(&g_logCs);
}

// ---------------------------------------------------------------- config

static int g_cfgPov            = 0;     // 0 = auto (engine->GetLocalPlayer(), follows mirv_pov)
static int g_cfgDwellMs        = 5000;  // v1 path / non-hijack: how long the card stays
static int g_cfgShowDelay      = 0;     // v1 path extra delay
static int g_cfgHideRound      = 1;     // hide on round_start / local spawn
static int g_cfgHijack         = 1;     // 1 = v2 camera hijack + native freezecam flow
static int g_cfgFallbackShowMs = 60;    // v3.17: game-time after death before forcing freezecam ourselves (live servers wait spec_freeze_deathanim_time=0.8s before FREEZECAM, which made the card show late)
static int g_cfgWatchdogMs     = 15000; // real-time safety net (hide + restore HLTV camera)
static int g_cfgHoldMs         = 3000;  // camera hijack duration after death: hold death view, no view switch
static int g_cfgSlideMs        = 350;  // v3.6: freeze panel slide duration (ms), steady linear slide

static void Trim(char* s)
{
    char* p = s;
    while (*p == ' ' || *p == '\t') p++;
    if (p != s) memmove(s, p, strlen(p) + 1);
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n'))
        s[--n] = 0;
}

static void ReadIni(void)
{
    g_cfgPov = 0; g_cfgDwellMs = 5000; g_cfgShowDelay = 0; g_cfgHideRound = 1;
    g_cfgHijack = 1; g_cfgFallbackShowMs = 60; g_cfgWatchdogMs = 15000; g_cfgHoldMs = 3000; g_cfgSlideMs = 350;
    FILE* f = fopen(g_szIniPath, "r");
    if (!f) return;
    char line[512];
    while (fgets(line, sizeof(line), f))
    {
        char* semi = strchr(line, ';');
        if (semi) *semi = 0;
        char* eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        char* k = line; char* v = eq + 1;
        Trim(k); Trim(v);
        int iv = atoi(v);
        if (_stricmp(k, "pov") == 0)              g_cfgPov = iv;
        else if (_stricmp(k, "dwellMs") == 0)     g_cfgDwellMs = iv < 0 ? 0 : iv;
        else if (_stricmp(k, "showDelayMs") == 0) g_cfgShowDelay = iv < 0 ? 0 : iv;
        else if (_stricmp(k, "hideOnRoundStart") == 0) g_cfgHideRound = iv ? 1 : 0;
        else if (_stricmp(k, "hijack") == 0)      g_cfgHijack = iv ? 1 : 0;
        else if (_stricmp(k, "fallbackShowMs") == 0) g_cfgFallbackShowMs = iv < 0 ? 0 : iv;
        else if (_stricmp(k, "watchdogMs") == 0)  g_cfgWatchdogMs = iv < 500 ? 500 : iv;
        else if (_stricmp(k, "holdMs") == 0)      g_cfgHoldMs = iv < 0 ? 0 : iv;
        else if (_stricmp(k, "slideMs") == 0)     g_cfgSlideMs = iv < 50 ? 50 : iv;
    }
    fclose(f);
}

// ---------------------------------------------------------------- engine helpers

static int EngineGetLocalPlayer(void)
{
    if (!g_engine) return -1;
    return ((FnGetLocalPlayer)VtEntry(g_engine, 0x30))(g_engine);
}

static int EngineGetPlayerForUserID(int userid)
{
    if (!g_engine || userid <= 0) return 0;
    return ((FnGetPlayerForUserID)VtEntry(g_engine, 0x24))(g_engine, userid);
}

static bool EngineIsHLTV(void)
{
    if (!g_engine) return false;
    return ((FnIsHLTV)VtEntry(g_engine, 0x174))(g_engine);
}

static int EvGetInt(void* ev, const char* key, int def)
{
    return ((FnGetInt)VtEntry(ev, 0x18))(ev, key, def);
}

static const char* EvGetString(void* ev, const char* key, const char* def)
{
    return ((FnGetString)VtEntry(ev, 0x24))(ev, key, def);
}

static void EvSetInt(void* ev, const char* key, int val)
{
    ((FnSetInt)VtEntry(ev, 0x34))(ev, key, val);
}

static float CurTime(void)
{
    if (!g_clientBase) return 0.0f;
    BYTE* gp = *(BYTE**)(g_clientBase + RVA_GPGLOBALS);
    if (!gp || (DWORD)gp < 0x10000u) return 0.0f;
    return *(float*)(gp + 0x10);
}

static BYTE* GetLocalPlayerPtr(void)
{
    if (!g_clientBase) return NULL;
    BYTE* p = *(BYTE**)(g_clientBase + RVA_S_PLOCAL);
    if (!p || (DWORD)p < 0x10000u) return NULL;
    return p;
}

// ---------------------------------------------------------------- v2: hijack state

static volatile LONG g_hijack = 0;        // 1 = force g_bEngineIsHLTV to 0 (camera hijack = hold view)
static volatile LONG g_povEntIndex = 0;   // entity index the POV player has (for GetViewEntity wrap)
static BYTE* volatile g_povPlayer = NULL; // C_BasePlayer* of the POV player while an episode is active
static volatile LONG g_holdPresent = 0;   // 1 = present DEATHCAM view (red fade + hold) after card shown
static volatile DWORD* g_ppCounter = NULL;       // v3.3 diag: PositionPanel call counter
static float g_interpLastDt = -10.0f;            // v3.3 diag
static volatile LONG g_interpLogCount = 0;       // v3.3 diag

struct EpisodeState
{
    volatile LONG state;     // 0 idle, 1 waiting for show_freezepanel, 2 shown (holding death view)
    volatile LONG armed;     // hijack actually enabled for this episode
    int   killer;
    int   victim;
    float deathCurtime;
    float holdEndCurtime;    // deathCurtime + holdMs/1000: camera hijack ends here
    DWORD deathTick;
    float showCurtime;
    DWORD showTick;
    int   forced;            // 1 = we forced FREEZECAM ourselves
    int   lastMode;
    float lastLogCurtime;
    int   rawMode;           // v3.3: last real snapshot values seen (to restore at hold end)
    DWORD rawObs;
    int   rawValid;
};
static EpisodeState g_ep;

// ---------------------------------------------------------------- v3.1 observer-view hooks
// During the 3s hold (after the card is shown) we present the dead POV player as
// OBS_MODE_DEATHCAM and with no observer target, so client.dll keeps rendering
// CalcDeathCamView (dead body view) + native red fade + POST_EFFECT_DEATH_CAM,
// and PostDataUpdate never fires the native hide_freezepanel when the GOTV
// snapshot switches the spectator to a teammate.

typedef int (__fastcall *FnGetObsMode)(void* self, void* dummy);
static FnGetObsMode     g_trampGetObsMode   = NULL;
static FnGetObsMode     g_trampGetObsTarget = NULL;

static int __fastcall HookGetObserverMode(void* self, void* dummy)
{
    if (g_hijack && g_holdPresent && self == (void*)g_povPlayer)
        return OBS_MODE_DEATHCAM;
    return g_trampGetObsMode(self, dummy);
}

static int __fastcall HookGetObserverTarget(void* self, void* dummy)
{
    if (g_hijack && g_holdPresent && self == (void*)g_povPlayer)
        return 0; // NULL: keep deathcam view (don't orbit / aim at any spectate target)
    return g_trampGetObsTarget(self, dummy);
}

// Replace the first 7 bytes (one full instruction: 80 b9 34 36 00 00 00 =
// cmp byte ptr [ecx+0x3634],0) of a function with E9 rel32 + 2 NOPs and build
// a trampoline that runs the original instruction and jumps back to site+7.
static bool InstallEntryDetour7(BYTE* site, void* hook, void** origTrampOut)
{
    static const BYTE kExpect[7] = { 0x80, 0xB9, 0x34, 0x36, 0x00, 0x00, 0x00 };
    if (memcmp(site, kExpect, 7) != 0)
    {
        Log("[detour] site %p prologue mismatch: %02X %02X %02X %02X %02X %02X %02X",
            site, site[0], site[1], site[2], site[3], site[4], site[5], site[6]);
        return false;
    }
    BYTE* t = (BYTE*)VirtualAlloc(NULL, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!t)
    {
        Log("[detour] VirtualAlloc trampoline FAILED err=%lu", GetLastError());
        return false;
    }
    memcpy(t, site, 7);
    BYTE* j = t + 7;
    j[0] = 0xE9;
    *(int*)(j + 1) = (int)((site + 7) - (j + 5));
    FlushInstructionCache(GetCurrentProcess(), t, 12);

    DWORD oldProt = 0;
    if (!VirtualProtect(site, 7, PAGE_EXECUTE_READWRITE, &oldProt))
    {
        Log("[detour] VirtualProtect FAILED err=%lu", GetLastError());
        VirtualFree(t, 0, MEM_RELEASE);
        return false;
    }
    site[0] = 0xE9;
    *(int*)(site + 1) = (int)(t - (site + 5));
    site[5] = 0x90;
    site[6] = 0x90;
    FlushInstructionCache(GetCurrentProcess(), site, 7);
    DWORD old2 = 0;
    VirtualProtect(site, 7, oldProt, &old2);
    if (origTrampOut) *origTrampOut = (void*)t;
    return true;
}

static bool g_obsHooksTried = false;
static bool g_obsHooksOk = false;

static void TryHookObserverFuncs(void)
{
    if (g_obsHooksTried) return;
    if (!g_clientBase) return;
    g_obsHooksTried = true;
    bool ok1 = InstallEntryDetour7(g_clientBase + RVA_GETOBVMODE,  (void*)&HookGetObserverMode,   (void**)&g_trampGetObsMode);
    bool ok2 = InstallEntryDetour7(g_clientBase + RVA_GETOBTARGET, (void*)&HookGetObserverTarget, (void**)&g_trampGetObsTarget);
    g_obsHooksOk = ok1 && ok2;
    Log("[obs] GetObserverMode hook=%d (tramp=%p) GetObserverTarget hook=%d (tramp=%p)",
        ok1 ? 1 : 0, g_trampGetObsMode, ok2 ? 1 : 0, g_trampGetObsTarget);
}

// ---- v3.12: suppress spectator-panel flash during hold ---------------------
// While the 3s hold is active the GOTV/demo snapshot still delivers
// m_iObserverMode=IN_EYE(4) + m_hObserverTarget=teammate inside
// ReadPacketEntities.  The recv proxy C_BasePlayer::SetObserverTarget() fires
// the game event "spec_target_updated" *synchronously there* (before any
// FrameStageNotify lock runs).  CCSGO_HudSpectator::FireGameEvent ->
// ForceRefreshPanels() calls ShouldShowSpecPlayerPanels() right inside the
// packet parse: it sees mode=4 + a valid target and AddClass
// "hud-spectator--visible" for one frame -> the spectator panel flashes while
// the kill card slides in.  Swallow that refresh event while an episode is
// active (state != 0) so the spectator HUD never refreshes from the transient
// snapshot values; normal spectating resumes once the hold ends.
static FnFireEventClientSide g_origFireEventClientSide = NULL;
static bool g_evtHookTried = false;
static bool g_evtHookOk = false;
static volatile LONG g_specEvtBlocked = 0;

static bool __fastcall HookFireEventClientSide(void* self, void* dummy, void* event)
{
    if (!g_origFireEventClientSide) return false;
    if (event && g_ep.state != 0)
    {
        const char* name = ((FnGetName)VtEntry(event, 0x04))(event);
        if (name && (strcmp(name, "spec_target_updated") == 0 || strcmp(name, "spec_mode_updated") == 0))
        {
            LONG n = InterlockedIncrement(&g_specEvtBlocked);
            if (n <= 12)
                Log("[spec] suppressed '%s' during episode (state=%ld hijack=%ld hold=%ld) t=%.3f (#%ld)",
                    name, (long)g_ep.state, (long)g_hijack, (long)g_holdPresent, CurTime(), n);
            return true;
        }
    }
    return g_origFireEventClientSide(self, event);
}

static void TryHookEventMgr(void)
{
    if (g_evtHookTried || !g_eventMgr) return;
    g_evtHookTried = true;
    void** vt = *(void***)g_eventMgr;
    if (!vt) { Log("[spec] eventMgr vtable null"); return; }
    int idx = 0x24 / 4; // IGameEventManager2::FireEventClientSide
    void* orig = vt[idx];
    if (!orig) { Log("[spec] FireEventClientSide slot null"); return; }
    g_origFireEventClientSide = (FnFireEventClientSide)orig;
    DWORD oldProt = 0;
    if (!VirtualProtect(&vt[idx], 4, PAGE_READWRITE, &oldProt))
    {
        Log("[spec] VirtualProtect(event vt) failed err=%lu", GetLastError());
        return;
    }
    vt[idx] = (void*)&HookFireEventClientSide;
    DWORD o2 = 0; VirtualProtect(&vt[idx], 4, oldProt, &o2);
    FlushInstructionCache(GetCurrentProcess(), &vt[idx], 4);
    g_evtHookOk = true;
    Log("[spec] FireEventClientSide hooked: eventMgr=%p vt=%p orig=%p", g_eventMgr, vt, orig);
}

static void ForceInitFreezeFields(BYTE* P, float now)
{
    *(volatile BYTE*)(P + P_OFF_CANSHOW)     = 0;
    // NOTE: do not touch m_bWasFreezeFraming here: native OnPreDataChanged owns it
    // and the native hide_freezepanel branch needs it to be 1 during FREEZECAM.
    *(volatile float*)(P + P_OFF_FREEZE_TIME) = now;
    *(volatile float*)(P + P_OFF_FREEZE_DIST) = 110.0f;
    *(volatile float*)(P + P_OFF_ZOFFSET)     = 0.0f;
    *(volatile BYTE*)(P + P_OFF_ABORTED)     = 0;
    *(volatile BYTE*)(P + P_OFF_SENT)        = 0;
    *(volatile BYTE*)(P + P_OFF_STARTED)     = 0;
}

// ---- v3.2: data-level hold lock -------------------------------------------
// Overwrites the fields that the (possibly inlined) native getters read, so the
// hold works even though function-entry hooks on the getters may be bypassed.
static volatile LONG g_holdLockLogged = 0;

static void ApplyHoldFieldLock(void)
{
    if (!g_hijack || !g_holdPresent) return;
    BYTE* P = g_povPlayer;
    if (!P) return;
    *(volatile int*)(P + P_OFF_OBSMODE)      = OBS_MODE_DEATHCAM; // 1
    *(volatile DWORD*)(P + P_OFF_OBSTARGET)  = 0xFFFFFFFFu;       // NULL handle
    *(volatile BYTE*)(P + P_OFF_WASFREEZE)   = 0;                 // blocks native hide_freezepanel
    if (!g_holdLockLogged)
    {
        g_holdLockLogged = 1;
        Log("[hold] field lock ON: P=%p mode=1(DEATHCAM) hObs=-1 wasFreeze=0 curtime=%.3f",
            P, CurTime());
    }
}

static void EndEpisode(const char* why)
{
    LONG old = InterlockedExchange(&g_ep.state, 0);
    g_ep.armed = 0;
    g_holdLockLogged = 0;
    // v3.3: the snapshot will NOT resend the observer props after we stop
    // overwriting them (delta compression: server value == baseline), so the
    // locally forced DEATHCAM/-1 would stick forever and the camera never goes
    // back to spectating a teammate.  Restore the last real snapshot values.
    {
        BYTE* P = g_povPlayer;
            int   rmode = g_ep.rawMode;
            DWORD robs  = g_ep.rawObs;
            // v3.6: if snapshot snapshot only ever showed our locked DEATHCAM/-1,
            // force normal spectate mode 4 so the camera never stays stuck.
            if (rmode < 0 || rmode == OBS_MODE_DEATHCAM || rmode == OBS_MODE_FREEZECAM)
                rmode = 4;
            if (P && g_ep.rawValid)
            {
                *(volatile int*)(P + P_OFF_OBSMODE)     = rmode;
                *(volatile DWORD*)(P + P_OFF_OBSTARGET) = robs;
                *(volatile BYTE*)(P + P_OFF_WASFREEZE)  = 0;
                Log("[ep end] restored snapshot observer fields: mode=%d hObs=0x%08X (raw mode=%d)", rmode, robs, g_ep.rawMode);
            }
            else if (P)
            {
                *(volatile int*)(P + P_OFF_OBSMODE)     = 4;
                *(volatile DWORD*)(P + P_OFF_OBSTARGET) = robs;
                *(volatile BYTE*)(P + P_OFF_WASFREEZE)  = 0;
                Log("[ep end] forced spectate mode=4 hObs=0x%08X (no raw snapshot)", robs);
            }
    }
    InterlockedExchange(&g_holdPresent, 0);
    g_povPlayer = NULL;
    InterlockedExchange(&g_hijack, 0);
    if (g_clientBase && g_engine)
    {
        BYTE real = EngineIsHLTV() ? 1 : 0;
        *(volatile BYTE*)(g_clientBase + RVA_G_HLTV) = real;
    }
    DWORD held = g_ep.showTick ? (GetTickCount() - g_ep.showTick) : 0;
    if (old != 0)
        Log("[ep end] %s (curtime=%.3f held=%lums forced=%d rawValid=%d posPanelCalls=%lu)",
            why, CurTime(), held, g_ep.forced, g_ep.rawValid,
            g_ppCounter ? (unsigned long)*g_ppCounter : 0ul);
}

static void ArmHijack(BYTE* P, float now)
{
    if (g_ep.armed) return;
    g_ep.armed = 1;
    InterlockedExchange(&g_hijack, 1);
    *(volatile BYTE*)(g_clientBase + RVA_G_HLTV) = 0;
    Log("[ep arm] hijack ON: mode=%d canShow=%d wasFreeze=%d curtime=%.3f",
        *(volatile int*)(P + P_OFF_OBSMODE), *(volatile BYTE*)(P + P_OFF_CANSHOW),
        *(volatile BYTE*)(P + P_OFF_WASFREEZE), now);
}

// ---------------------------------------------------------------- event firing

static volatile LONG g_cardShown = 0;

// v3.6 slide tuning: linear, time-based slide (alpha = dt / remaining_time)
static volatile float g_hookSlideDur = 1.5f;   // total slide duration (s), set from cfg slideMs
static float g_hookMaxDt           = 0.25f;    // per-call delta clamp (s)
static float g_hookEps             = 0.0001f;  // denominator floor
static volatile float g_slideLastCurtime = 0.0f;
static volatile float g_slideLastAlpha = 0.0f;   // v3.6b diag: last alpha returned by stub B
static volatile float g_slideDbgNow = 0.0f, g_slideDbgLast = 0.0f, g_slideDbgRawDx = 0.0f;
static volatile float g_slideFirstDx = 0.0004f;    // v3.14: tiny first-step dx so the panel's first PositionPanel step produces a (barely) different y -> native applies the (negative = above-screen) start transform immediately
static volatile void* g_ppLastThis = NULL;       // v3.6b diag: last PositionPanel 'this'
static volatile LONG  g_ppYMin = 0x7FFFFFFF;
static volatile LONG  g_ppYMax = -1;
// v3.14: start the slide from ABOVE the screen.  On the first PositionPanel call of
// an episode we overwrite m_nFreezePanelPosY (this+0x144, normally reset to 0 in the
// native show handler) with a negative screen-pixel Y; the native Lerp then slides
// linearly from that point down to the normal target, so the card visibly drops in
// from above the top edge instead of starting at the top pixel.
static volatile LONG g_negStartY = -140;         // negative start Y in screen px (set from screen height in InitThread)
static volatile LONG g_posStartApplied = 0;      // 1 = negative start already injected for this episode

static void FireShowEvent(int killer, int victim)
{
    if (!g_eventMgr) return;
    g_slideLastCurtime = 0.0f;
    g_slideLastAlpha = 0.0f;
    g_ppYMin = 0x7FFFFFFF; g_ppYMax = -1;
    void* ev = ((FnCreateEvent)VtEntry(g_eventMgr, 0x1c))(g_eventMgr, "show_freezepanel", 1, NULL);
    if (!ev)
    {
        Log("[event] CreateEvent(show_freezepanel) FAILED");
        return;
    }
    EvSetInt(ev, "killer",       killer);
    EvSetInt(ev, "victim",       victim);
    EvSetInt(ev, "hits_taken",   0);
    EvSetInt(ev, "damage_taken", 0);
    EvSetInt(ev, "hits_given",   0);
    EvSetInt(ev, "damage_given", 0);
    bool ok = ((FnFireEventClientSide)VtEntry(g_eventMgr, 0x24))(g_eventMgr, ev);
    InterlockedExchange(&g_cardShown, 1);
    Log("[event] fired show_freezepanel killer=%d victim=%d ok=%d", killer, victim, ok ? 1 : 0);
}

static void FireHideEvent(void)
{
    if (!g_eventMgr) return;
    void* ev = ((FnCreateEvent)VtEntry(g_eventMgr, 0x1c))(g_eventMgr, "hide_freezepanel", 1, NULL);
    if (!ev)
    {
        Log("[event] CreateEvent(hide_freezepanel) FAILED");
        return;
    }
    bool ok = ((FnFireEventClientSide)VtEntry(g_eventMgr, 0x24))(g_eventMgr, ev);
    InterlockedExchange(&g_cardShown, 0);
    Log("[event] fired hide_freezepanel ok=%d", ok ? 1 : 0);
}

// ---------------------------------------------------------------- v2: per-frame tick (game thread)
// Called from the FrameStageNotify thunk at FRAME_RENDER_START (stage == 5).

// ---------------------------------------------------------------- v3.3 diagnostics
// 1) call the game's own C_CSPlayer::GetFreezeFrameInterpolant (RVA 0x3EC0E0)
//    to log the actual slide interpolant (0 -> 1).
// 2) count calls to CCSGO_HudFreezePanel::PositionPanel (RVA 0x520CE0) via a tiny
//    asm stub that only does `pushfd/push eax; inc [counter]; pop eax/popfd` and
//    then runs the 6 original prologue bytes + jmp back.  Tells us if the HUD
//    ProcessInput→PositionPanel really runs every frame in a GOTV demo.
#define RVA_GET_INTERP   0x3EC0E0
#define RVA_POSPANEL     0x520CE0

typedef float (__fastcall *FnGetInterp)(void* self, void* dummy);
static FnGetInterp g_fnGetInterp = NULL;
static bool g_ppHookTried = false;

// v3.4 slide hooks
#define RVA_DELAYCALL    0x520DDCu   // `call 0x4b8ef0` in PositionPanel: get HltvReplayDelay
#define RVA_DELAYFN      0x4B8EF0u
#define RVA_REPLAYSYS    0x5264D60u  // global HltvReplaySystem-ish object read by 0x4b8ef0
static float g_hookInvTravel = 1.0f / 0.35f; // slide duration 0.35s
static float g_hookOne = 1.0f;
static float g_hookThree = 3.0f;
static bool g_slideHooksTried = false;

static void TryInstallSlideHooks(void)
{
    if (g_slideHooksTried || !g_clientBase) return;
    g_slideHooksTried = true;

    BYTE* mem = (BYTE*)VirtualAlloc(NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!mem) { Log("[slide] VirtualAlloc failed"); return; }
    BYTE* s = mem;
    int n = 0;

    // --- Stub A: replaces the call to 0x104b8ef0 (HltvReplayDelay) inside PositionPanel
    //     during our hold: forces result 0 so PositionPanel takes the sliding branch.
    BYTE* siteA = g_clientBase + RVA_DELAYCALL;
    if (siteA[0] != 0xE8)
    {
        Log("[slide] delay call site mismatch: %02X %02X %02X %02X %02X", siteA[0], siteA[1], siteA[2], siteA[3], siteA[4]);
        return;
    }
    int origRel = *(int*)(siteA + 1);
    BYTE* origTargetA = siteA + 5 + origRel;
    BYTE* stubA = s + n;
    s[n++] = 0x83; s[n++] = 0x3D; *(DWORD*)(s + n) = (DWORD)&g_holdPresent; n += 4; s[n++] = 0x00; // cmp [hold],0
    s[n++] = 0x74; s[n++] = 0x03;                 // je +3
    s[n++] = 0x31; s[n++] = 0xC0;                 // xor eax,eax
    s[n++] = 0xC3;                                // ret
    s[n++] = 0xE9; *(int*)(s + n) = (int)(origTargetA - (stubA + n + 4)); n += 4; // jmp origFn
    memset(s + n, 0xCC, 16); n += 16;

    // --- Stub B: detour C_CSPlayer::GetFreezeFrameInterpolant (0x103EC0E0)
    //     v3.6: linear, time-based slide.  alpha = dt / (slideDur - elapsed),
    //     where dt = curtime - last call curtime (0 on a 2nd call in the same
    //     frame => alpha 0 => no compounding) and elapsed = curtime - fstart.
    //     Since native PositionPanel does y = y + (target-y)*alpha, this yields
    //     y(t) = y0 + (target-y0) * (t / slideDur): an exact steady linear slide
    //     with NO initial delay and NO sudden rush at the end.
    BYTE* siteB = g_clientBase + RVA_GET_INTERP;
    static const BYTE expectB[6] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x08 };
    bool siteBOk = memcmp(siteB, expectB, 6) == 0;
    if (!siteBOk)
    {
        Log("[slide] GetInterp prologue mismatch: %02X %02X %02X %02X %02X %02X",
            siteB[0], siteB[1], siteB[2], siteB[3], siteB[4], siteB[5]);
    }
    BYTE* stubB = s + n;
    s[n++] = 0x83; s[n++] = 0x3D; *(DWORD*)(s + n) = (DWORD)&g_holdPresent; n += 4; s[n++] = 0x00; // cmp [hold],0
    s[n++] = 0x0F; s[n++] = 0x84; int jeRelPos = n - (int)(stubB - s); *(int*)(stubB + jeRelPos) = 0; n += 4;  // je orig (offset relative to stubB!)
    // mov eax,[gpGlobalsSlot]
    s[n++] = 0xA1; *(DWORD*)(s + n) = (DWORD)(g_clientBase + RVA_GPGLOBALS); n += 4;
    // movss xmm0,[eax+0x10]   ; curtime
    s[n++] = 0xF3; s[n++] = 0x0F; s[n++] = 0x10; s[n++] = 0x40; s[n++] = 0x10;
    // movss xmm1,[&g_slideLastCurtime]
    s[n++] = 0xF3; s[n++] = 0x0F; s[n++] = 0x10; s[n++] = 0x0D; *(DWORD*)(s + n) = (DWORD)&g_slideLastCurtime; n += 4;
    // v3.10 first-call fix: if last==0, use xmm1 = curtime - g_slideFirstDx so dx = tiny (starts at very top, no initial jump)
    s[n++] = 0x83; s[n++] = 0x3D; *(DWORD*)(s + n) = (DWORD)&g_slideLastCurtime; n += 4; s[n++] = 0x00; // cmp dword [last],0
    s[n++] = 0x75; s[n++] = 0x0C;                 // jne +12 (skip 4-byte movss + 8-byte subss below)
    s[n++] = 0xF3; s[n++] = 0x0F; s[n++] = 0x10; s[n++] = 0xC8;                                       // movss xmm1,xmm0
    s[n++] = 0xF3; s[n++] = 0x0F; s[n++] = 0x5C; s[n++] = 0x0D; *(DWORD*)(s + n) = (DWORD)&g_slideFirstDx; n += 4; // subss xmm1,[firstDx]
    // movss [&g_slideLastCurtime],xmm0
    s[n++] = 0xF3; s[n++] = 0x0F; s[n++] = 0x11; s[n++] = 0x05; *(DWORD*)(s + n) = (DWORD)&g_slideLastCurtime; n += 4;
    // subss xmm0,xmm1   ; dx = now - last
    s[n++] = 0xF3; s[n++] = 0x0F; s[n++] = 0x5C; s[n++] = 0xC1;
    // clamp dx to [0, g_hookMaxDt]
    s[n++] = 0x0F; s[n++] = 0x57; s[n++] = 0xC9;                       // xorps xmm1,xmm1
    s[n++] = 0xF3; s[n++] = 0x0F; s[n++] = 0x5F; s[n++] = 0xC1;        // maxss xmm0,xmm1
    s[n++] = 0xF3; s[n++] = 0x0F; s[n++] = 0x10; s[n++] = 0x0D; *(DWORD*)(s + n) = (DWORD)&g_hookMaxDt; n += 4;
    s[n++] = 0xF3; s[n++] = 0x0F; s[n++] = 0x5D; s[n++] = 0xC1;        // minss xmm0,xmm1
    // elapsed = now - fstart: movss xmm1,[eax+0x10]; subss xmm1,[ecx+P_OFF_FREEZE_TIME]
    s[n++] = 0xF3; s[n++] = 0x0F; s[n++] = 0x10; s[n++] = 0x48; s[n++] = 0x10;
    s[n++] = 0xF3; s[n++] = 0x0F; s[n++] = 0x5C; s[n++] = 0x89; *(DWORD*)(s + n) = P_OFF_FREEZE_TIME; n += 4;
    // xmm2 = slideDur - elapsed ; clamp denom >= eps
    s[n++] = 0xF3; s[n++] = 0x0F; s[n++] = 0x10; s[n++] = 0x15; *(DWORD*)(s + n) = (DWORD)&g_hookSlideDur; n += 4;
    s[n++] = 0xF3; s[n++] = 0x0F; s[n++] = 0x5C; s[n++] = 0xD1;        // subss xmm2,xmm1
    s[n++] = 0xF3; s[n++] = 0x0F; s[n++] = 0x10; s[n++] = 0x1D; *(DWORD*)(s + n) = (DWORD)&g_hookEps; n += 4;
    s[n++] = 0xF3; s[n++] = 0x0F; s[n++] = 0x5F; s[n++] = 0xD3;        // maxss xmm2,xmm3
    // alpha = dx / denom
    s[n++] = 0xF3; s[n++] = 0x0F; s[n++] = 0x5E; s[n++] = 0xC2;        // divss xmm0,xmm2
    // clamp alpha to [0,1]
    s[n++] = 0x0F; s[n++] = 0x57; s[n++] = 0xC9;
    s[n++] = 0xF3; s[n++] = 0x0F; s[n++] = 0x5F; s[n++] = 0xC1;
    s[n++] = 0xF3; s[n++] = 0x0F; s[n++] = 0x10; s[n++] = 0x0D; *(DWORD*)(s + n) = (DWORD)&g_hookOne; n += 4;
    s[n++] = 0xF3; s[n++] = 0x0F; s[n++] = 0x5D; s[n++] = 0xC1;
    // movss [&g_slideLastAlpha], xmm0  (v3.6b diag)
    s[n++] = 0xF3; s[n++] = 0x0F; s[n++] = 0x11; s[n++] = 0x05; *(DWORD*)(s + n) = (DWORD)&g_slideLastAlpha; n += 4;
    s[n++] = 0xC3; // ret
    if (n > 0x138) { Log("[slide] stub B overflow (%d)", n); return; }
    while (n < 0x140) s[n++] = 0xCC;
    BYTE* origB = s + n;
    *(int*)(stubB + jeRelPos) = (int)(origB - (stubB + jeRelPos + 4));
    s[n++] = 0x55; s[n++] = 0x8B; s[n++] = 0xEC; s[n++] = 0x83; s[n++] = 0xEC; s[n++] = 0x08; // orig prologue
    s[n++] = 0x68; *(DWORD*)(s + n) = (DWORD)(siteB + 6); n += 4; // push siteB+6
    s[n++] = 0xC3; // ret
    {
        char hex[700]; int p = 0; hex[0] = 0;
        for (BYTE* q = stubB; q < s + n && p < 660; ++q)
            p += wsprintfA(hex + p, "%02X", *q);
        Log("[slide] stubB(%d bytes @%p): %s", (int)(s + n - stubB), stubB, hex);
        Log("[slide] addrs: last=%p dur=%p maxdt=%p one=%p alpha=%p gpSlot=%p",
            (void*)&g_slideLastCurtime, (void*)&g_hookSlideDur, (void*)&g_hookMaxDt,
            (void*)&g_hookOne, (void*)&g_slideLastAlpha, (void*)(g_clientBase + RVA_GPGLOBALS));
    }
    FlushInstructionCache(GetCurrentProcess(), mem, n);

    // patch site A
    DWORD oldProt = 0;
    if (VirtualProtect(siteA, 5, PAGE_EXECUTE_READWRITE, &oldProt))
    {
        BYTE patch[5]; patch[0] = 0xE8; *(int*)(patch + 1) = (int)(stubA - (siteA + 5));
        memcpy(siteA, patch, 5);
        FlushInstructionCache(GetCurrentProcess(), siteA, 5);
        DWORD o2 = 0; VirtualProtect(siteA, 5, oldProt, &o2);
        Log("[slide] delay-call hook installed: site=%p stub=%p orig=%p", siteA, stubA, origTargetA);
    }
    else Log("[slide] siteA VirtualProtect failed err=%lu", GetLastError());

    // patch site B
    if (siteBOk && VirtualProtect(siteB, 6, PAGE_EXECUTE_READWRITE, &oldProt))
    {
        BYTE patch[6]; patch[0] = 0xE9; *(int*)(patch + 1) = (int)(stubB - (siteB + 5)); patch[5] = 0x90;
        memcpy(siteB, patch, 6);
        FlushInstructionCache(GetCurrentProcess(), siteB, 6);
        DWORD o2 = 0; VirtualProtect(siteB, 6, oldProt, &o2);
        Log("[slide] GetInterp hook installed: site=%p stub=%p", siteB, stubB);
    }
    else Log("[slide] siteB hook skipped");

    g_fnGetInterp = NULL; // C call returns NaN garbage (SSE float ABI) - use manual diag
}

static void TryHookPositionPanelCounter(void)
{
    if (g_ppHookTried || !g_clientBase) return;
    g_ppHookTried = true;
    BYTE* site = g_clientBase + RVA_POSPANEL;
    static const BYTE expect[6] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x30 };
    if (memcmp(site, expect, 6) != 0)
    {
        Log("[diag] PositionPanel prologue mismatch: %02X %02X %02X %02X %02X %02X",
            site[0], site[1], site[2], site[3], site[4], site[5]);
        return;
    }
    BYTE* mem = (BYTE*)VirtualAlloc(NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!mem) { Log("[diag] PositionPanel alloc failed"); return; }
    DWORD* counter = (DWORD*)(mem + 0x100);
    *counter = 0;
    BYTE* s = mem;
    int n = 0;
    s[n++] = 0x9C;                                  // pushfd
    s[n++] = 0x50;                                  // push eax
    // v3.14: on the first PositionPanel of an episode, inject negative start Y
    //   if (g_holdPresent && !g_posStartApplied) { g_posStartApplied=1; [ecx+0x144]=g_negStartY; }
    s[n++] = 0x83; s[n++] = 0x3D; *(DWORD*)(s + n) = (DWORD)&g_holdPresent; n += 4; s[n++] = 0x00; // cmp [hold],0
    s[n++] = 0x74; int jePos1 = n; n++;             // je skip
    s[n++] = 0x83; s[n++] = 0x3D; *(DWORD*)(s + n) = (DWORD)&g_posStartApplied; n += 4; s[n++] = 0x00; // cmp applied,0
    s[n++] = 0x75; int jnePos1 = n; n++;            // jne skip
    s[n++] = 0xC7; s[n++] = 0x05; *(DWORD*)(s + n) = (DWORD)&g_posStartApplied; n += 4; *(DWORD*)(s + n) = 1; n += 4; // mov applied,1
    s[n++] = 0xC7; s[n++] = 0x81; *(DWORD*)(s + n) = 0x144; n += 4; *(DWORD*)(s + n) = (DWORD)g_negStartY; n += 4; // mov [ecx+0x144], g_negStartY
    int skipPos = n;
    s[jePos1]  = (BYTE)(skipPos - (jePos1 + 1));
    s[jnePos1] = (BYTE)(skipPos - (jnePos1 + 1));
    s[n++] = 0x89; s[n++] = 0x0D; *(DWORD*)(s + n) = (DWORD)&g_ppLastThis; n += 4; // mov [g_ppLastThis], ecx
    s[n++] = 0xB8; *(DWORD*)(s + n) = (DWORD)counter; n += 4; // mov eax, counter
    s[n++] = 0xFF; s[n++] = 0x00;                   // inc dword ptr [eax]
    s[n++] = 0x58;                                  // pop eax
    s[n++] = 0x9D;                                  // popfd
    memcpy(s + n, site, 6); n += 6;                 // original prologue
    s[n++] = 0xE9; *(int*)(s + n) = (int)((site + 6) - (s + n + 4)); n += 4; // jmp site+6
    FlushInstructionCache(GetCurrentProcess(), mem, n);

    DWORD oldProt = 0;
    if (!VirtualProtect(site, 6, PAGE_EXECUTE_READWRITE, &oldProt))
    { Log("[diag] PositionPanel VirtualProtect failed err=%lu", GetLastError()); return; }
    BYTE patch[6];
    patch[0] = 0xE9;
    *(int*)(patch + 1) = (int)(mem - (site + 5));
    patch[5] = 0x90;
    memcpy(site, patch, 6);
    FlushInstructionCache(GetCurrentProcess(), site, 6);
    DWORD old2 = 0;
    VirtualProtect(site, 6, oldProt, &old2);
    g_ppCounter = counter;
    Log("[diag] PositionPanel counter installed (stub=%p counter=%p)", mem, counter);
}

static void LogInterpDiag(BYTE* P, float dt)
{
    if (!g_clientBase) return;
    if (dt < 0.0f || dt > 0.75f) return;
    if (dt - g_interpLastDt < 0.04f && dt >= g_interpLastDt) return;
    if (g_interpLogCount > 60) return;
    g_interpLastDt = dt;
    InterlockedIncrement(&g_interpLogCount);
    DWORD raw0 = *(volatile DWORD*)(g_clientBase + 0xDEB0DC);
    DWORD raw1 = *(volatile DWORD*)(g_clientBase + 0xDEB144);
    DWORD key0 = raw0 ^ 0x10DEB0B0u, key1 = raw1 ^ 0x10DEB118u;
    float dec0, dec1; memcpy(&dec0, &key0, 4); memcpy(&dec1, &key1, 4);
    DWORD cc  = *(volatile DWORD*)(g_clientBase + 0xDEB0CC);
    DWORD osd  = *(volatile DWORD*)(g_clientBase + RVA_REPLAYSYS + 0xc);
    DWORD osd2 = *(volatile DWORD*)(g_clientBase + RVA_REPLAYSYS + 0x14);
    BYTE  bflag = *(volatile BYTE*)(P + 0x11748);
    int ppY = -1, ppVis = -1;
    BYTE* ppt = (BYTE*)g_ppLastThis;
    if (ppt)
    {
        ppY = *(volatile int*)(ppt + 0x144);
        ppVis = (int)*(volatile BYTE*)(ppt + 0x149);
        if (ppY < (LONG)g_ppYMin) g_ppYMin = ppY;
        if (ppY > (LONG)g_ppYMax) g_ppYMax = ppY;
    }
    Log("[diag] dt=%.3f fstart=%.3f bLong=%d travel(raw=%08X dec=%.4f cc=%08X) long(raw=%08X dec=%.4f) replaySys(c=0x%08X/0x%08X) posPanelCalls=%lu slideDur=%.2f last=%.3f alpha=%.4f y=%d[%d..%d] vis=%d dbg(now=%.4f last=%.4f rawdx=%.4f)",
        dt, *(volatile float*)(P + P_OFF_FREEZE_TIME), (int)bflag,
        raw0, dec0, cc, raw1, dec1, osd, osd2,
        g_ppCounter ? (unsigned long)*g_ppCounter : 0ul,
        (double)g_hookSlideDur, (double)g_slideLastCurtime,
        (double)g_slideLastAlpha, ppY, (int)g_ppYMin, (int)g_ppYMax, ppVis,
        (double)g_slideDbgNow, (double)g_slideDbgLast, (double)g_slideDbgRawDx);
}

static void EpisodeTick(void)
{
    if (g_ep.state == 0) return;
    if (!g_clientBase || !g_engine) return;

    BYTE* P = GetLocalPlayerPtr();
    if (!P)
    {
        Log("[tick] local player ptr null -> abort episode");
        EndEpisode("no-localplayer");
        return;
    }

    float now   = CurTime();
    int   mode  = *(volatile int*)(P + P_OFF_OBSMODE);
    BYTE  canShow  = *(volatile BYTE*)(P + P_OFF_CANSHOW);
    BYTE  wasFreeze = *(volatile BYTE*)(P + P_OFF_WASFREEZE);
    float fstart = *(volatile float*)(P + P_OFF_FREEZE_TIME);
    int   state = g_ep.state;

    if (mode != g_ep.lastMode)
    {
        Log("[tick] mode %d -> %d | dt=%.2f canShow=%d wasFreeze=%d fstart=%.2f",
            g_ep.lastMode, mode, now - g_ep.deathCurtime, canShow, wasFreeze, fstart);
        g_ep.lastMode = mode;
    }
    if (now - g_ep.lastLogCurtime >= 0.5f)
    {
        g_ep.lastLogCurtime = now;
        int tickY = -1;
        if (g_ppLastThis) tickY = *(volatile int*)((BYTE*)g_ppLastThis + 0x144);
        Log("[tick] state=%d hold=%ld dt=%.2f/%.2f mode=%d canShow=%d wasFreeze=%d fstart=%.2f hObs=0x%08X gbHltv=%d engHLTV=%d deathFx=%d y=%d yRange=%d..%d alpha=%.4f",
            state, (long)g_holdPresent, now - g_ep.deathCurtime, g_ep.holdEndCurtime - g_ep.deathCurtime,
            mode, canShow, wasFreeze, fstart,
            *(volatile DWORD*)(P + P_OFF_OBSTARGET),
            (int)*(volatile unsigned char*)(g_clientBase + RVA_G_HLTV),
            EngineIsHLTV() ? 1 : 0,
            *(volatile int*)(P + 0x3384),
            tickY, (int)g_ppYMin, (int)g_ppYMax, (double)g_slideLastAlpha);
    }

    // v3.3 diagnostics: native slide interpolant + PositionPanel call counter
    LogInterpDiag(P, now - g_ep.deathCurtime);

    // arm the hijack once the snapshot shows the player in death-cam / freezecam
    if (!g_ep.armed && (mode == OBS_MODE_DEATHCAM || mode == OBS_MODE_FREEZECAM))
        ArmHijack(P, now);

    // hold window elapsed -> close the card and give the camera back (switch to teammate)
    if (g_ep.holdEndCurtime > 0.0f && now >= g_ep.holdEndCurtime)
    {
        if (g_cardShown)
            FireHideEvent();
        EndEpisode("hold-end");
        return;
    }

    if (state == 1)
    {
        float dt = now - g_ep.deathCurtime;

        // snapshot never delivered DEATHCAM/FREEZECAM: arm now
        if (!g_ep.armed && dt >= (float)g_cfgFallbackShowMs * 0.001f)
        {
            Log("[fallback] dt=%.2f no DEATHCAM/FREEZECAM in snapshot (mode=%d) -> force mode=2 + arm", dt, mode);
            *(volatile int*)(P + P_OFF_OBSMODE) = OBS_MODE_FREEZECAM;
            g_ep.lastMode = OBS_MODE_FREEZECAM;
            mode = OBS_MODE_FREEZECAM;
            ArmHijack(P, now);
        }

        // still waiting for show_freezepanel after fallbackShowMs -> synthesize it
        if (dt >= (float)g_cfgFallbackShowMs * 0.001f)
        {
            if (mode != OBS_MODE_FREEZECAM)
            {
                Log("[fallback] dt=%.2f mode=%d -> force m_iObserverMode=2", dt, mode);
                *(volatile int*)(P + P_OFF_OBSMODE) = OBS_MODE_FREEZECAM;
                g_ep.lastMode = OBS_MODE_FREEZECAM;
            }
            ForceInitFreezeFields(P, now);
            g_ep.forced = 1;
            Log("[fallback] manual freezecam init + show (killer=%d victim=%d) curtime=%.3f",
                g_ep.killer, g_ep.victim, now);
            FireShowEvent(g_ep.killer, g_ep.victim);
            if (g_ep.state == 1)
            {
                g_ep.state = 2;
                g_ep.showCurtime = now;
                g_ep.showTick = GetTickCount();
                InterlockedExchange(&g_holdPresent, 1);
            }
        }
    }
    else if (state == 2)
    {
        DWORD held = GetTickCount() - g_ep.showTick;
        if (held > (DWORD)g_cfgWatchdogMs)
        {
            Log("[fallback] card held %lums > %dms -> manual hide & release (mode=%d forced=%d)",
                held, g_cfgWatchdogMs, mode, g_ep.forced);
            FireHideEvent();
            EndEpisode("watchdog-hide");
        }
    }
}

// ---------------------------------------------------------------- v2: FrameStageNotify thunk target

static volatile LONG g_fsnDbgLogs = 0;
static int g_fsnLastStage = -1;

extern "C" unsigned char __cdecl PovCard_OnFsn(unsigned char alValue, int stage)
{
    // v3.3: sample the raw snapshot values before we lock them again.  Snapshot
    // updates overwrite the fields transiently; the first FSN call after that
    // still sees the real values (not our 1 / -1 lock) -> remember them so that
    // EndEpisode() can restore them and the normal spectate flow resumes.
    if (g_povPlayer && g_holdPresent && g_ep.state != 0)
    {
        BYTE* PP = g_povPlayer;
        int fm = *(volatile int*)(PP + P_OFF_OBSMODE);
        DWORD fo = *(volatile DWORD*)(PP + P_OFF_OBSTARGET);
        if (!(fm == OBS_MODE_DEATHCAM && fo == 0xFFFFFFFFu))
        {
            g_ep.rawMode = fm;
            g_ep.rawObs = fo;
            g_ep.rawValid = 1;
        }
    }
    if (g_clientBase && (g_hijack || g_ep.state != 0))
    {
        unsigned char gb = *(volatile unsigned char*)(g_clientBase + RVA_G_HLTV);
        // anomaly: global was not 0 although hijack is on => someone else wrote it
        if (g_hijack && gb != 0 && g_fsnDbgLogs < 120 && stage != g_fsnLastStage)
        {
            InterlockedIncrement(&g_fsnDbgLogs);
            Log("[fsn] ANOMALY g_bEngineIsHLTV=%d before store at stage=%d (hijack=1 al=%d)", (int)gb, stage, (int)alValue);
        }
        if (stage != g_fsnLastStage && g_fsnDbgLogs < 120)
        {
            g_fsnLastStage = stage;
            if (stage == 1 || stage == 5 || stage == 6)
            {
                InterlockedIncrement(&g_fsnDbgLogs);
                Log("[fsn] stage=%d al=%d gBefore=%d hijack=%ld epState=%ld", stage, (int)alValue, (int)gb,
                    (long)g_hijack, (long)g_ep.state);
            }
        }
    }
    if (stage == 5) // FRAME_RENDER_START
    {
        if (g_ep.state != 0)
            EpisodeTick();
    }
    // v3.2: after the tick (which wants to see the raw snapshot values), lock
    // the observer fields for every stage so snapshot data / OnPreDataChanged /
    // view setup / colour-correction all observe OBS_MODE_DEATHCAM + no target.
    // Done on every FSN call because the next snapshot update may overwrite them.
    if (g_hijack && g_holdPresent)
        ApplyHoldFieldLock();
    return g_hijack ? 0 : alValue;
}

// ---------------------------------------------------------------- v2: patch + render hook

static bool  g_patchTried = false;
static bool  g_patchOk    = false;
static BYTE* g_thunk      = NULL;

static bool TryApplyFsnPatch(void)
{
    if (g_patchTried) return g_patchOk;
    if (!g_clientBase) return false;
    g_patchTried = true;

    BYTE* p = g_clientBase + RVA_FSN_PATCH;
    DWORD expectImm = (DWORD)(g_clientBase + RVA_G_HLTV);
    if (p[0] != 0xA2 || *(DWORD*)(p + 1) != expectImm || p[-2] != 0xFF || p[-1] != 0xD0)
    {
        Log("[patch] FSN patch site mismatch: bytes=%02X %02X %02X %02X %02X imm=%08X expect=%08X",
            p[0], p[1], p[2], p[3], p[4], *(DWORD*)(p + 1), expectImm);
        return false;
    }

    BYTE* t = (BYTE*)VirtualAlloc(NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!t)
    {
        Log("[patch] VirtualAlloc thunk FAILED err=%lu", GetLastError());
        return false;
    }

    BYTE* c = t;
    *c++ = 0x9C;                                   // pushfd
    *c++ = 0x51;                                   // push ecx
    *c++ = 0x52;                                   // push edx
    *c++ = 0x50;                                   // push eax
    *c++ = 0x0F; *c++ = 0xB6; *c++ = 0xC0;         // movzx eax, al
    *c++ = 0x8B; *c++ = 0x55; *c++ = 0x08;         // mov edx, [ebp+8]  (curStage)
    *c++ = 0x52;                                   // push edx (arg2 stage)
    *c++ = 0x50;                                   // push eax (arg1 al value)
    *c++ = 0xE8;                                   // call PovCard_OnFsn
    {
        int relOff = (int)(c - t);
        DWORD fn = (DWORD)&PovCard_OnFsn;
        *(int*)(t + relOff) = (int)(fn - (DWORD)(c + 4));
        c += 4;
    }
    *c++ = 0x83; *c++ = 0xC4; *c++ = 0x08;         // add esp, 8
    *c++ = 0xA2;                                   // mov [g_bEngineIsHLTV], al
    *(DWORD*)c = (DWORD)(g_clientBase + RVA_G_HLTV);
    c += 4;
    *c++ = 0x58;                                   // pop eax
    *c++ = 0x5A;                                   // pop edx
    *c++ = 0x59;                                   // pop ecx
    *c++ = 0x9D;                                   // popfd
    *c++ = 0xC3;                                   // ret
    FlushInstructionCache(GetCurrentProcess(), t, (SIZE_T)(c - t));

    DWORD oldProt = 0;
    if (!VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &oldProt))
    {
        Log("[patch] VirtualProtect FAILED err=%lu", GetLastError());
        return false;
    }
    *(int*)(p + 1) = (int)((DWORD)t - (DWORD)(p + 5));
    FlushInstructionCache(GetCurrentProcess(), p, 5);
    *p = 0xE8; // opcode last, so the instruction is only valid once complete
    FlushInstructionCache(GetCurrentProcess(), p, 5);
    DWORD old2 = 0;
    VirtualProtect(p, 5, oldProt, &old2);

    g_thunk = t;
    g_patchOk = true;
    Log("[patch] FSN patched: site=%p thunk=%p g_hltv=%p", p, t, (void*)(g_clientBase + RVA_G_HLTV));
    return true;
}

static int (__fastcall *g_origGetViewEntity)(void* self, void* dummy) = NULL;
static bool g_renderHookTried = false;
static bool g_renderHookOk = false;

static int __fastcall HookGetViewEntity(void* self, void* dummy)
{
    if (g_hijack)
    {
        LONG ei = g_povEntIndex;
        if (ei > 0)
            return (int)ei;
    }
    return g_origGetViewEntity(self, dummy);
}

static bool TryHookRender(void)
{
    if (g_renderHookTried) return g_renderHookOk;
    if (!g_clientBase) return false;
    g_renderHookTried = true;

    void* rv = *(void**)(g_clientBase + RVA_G_RENDER);
    if (!rv)
    {
        Log("[render] render global is null");
        return false;
    }
    void** vt = *(void***)rv;
    if (!vt)
        return false;
    // IVRenderView vtable (verified against ivrenderview.h, VEngineRenderView014):
    //   slot 30 (0x78) OLD_SetProjectionMatrix
    //   slot 31 (0x7c) GetLightAtPoint
    //   slot 32 (0x80) GetViewEntity   <-- this one
    //   slot 33 (0x84) IsViewEntity
    //   slot 34 (0x88) GetFieldOfView  (v2 wrongly patched this -> FOV garbage)
    int idx = 0x80 / 4; // IVRenderView::GetViewEntity
    void* orig = vt[idx];
    if (!orig)
    {
        Log("[render] vtable slot 0x88 is null");
        return false;
    }
    g_origGetViewEntity = (int (__fastcall*)(void*, void*))orig;

    DWORD oldProt = 0;
    if (!VirtualProtect(&vt[idx], 4, PAGE_READWRITE, &oldProt))
    {
        Log("[render] VirtualProtect(vtable) FAILED err=%lu", GetLastError());
        return false;
    }
    vt[idx] = (void*)&HookGetViewEntity;
    DWORD old2 = 0;
    VirtualProtect(&vt[idx], 4, oldProt, &old2);
    FlushInstructionCache(GetCurrentProcess(), &vt[idx], 4);

    g_renderHookOk = true;
    int ve = g_origGetViewEntity(rv, NULL);
    Log("[render] GetViewEntity hooked: rv=%p vt=%p orig=%p initialVE=%d", rv, vt, orig, ve);
    return true;
}

// ---------------------------------------------------------------- v1 card state / timers

static HWND      g_hwnd    = NULL;
static WNDPROC   g_oldProc = NULL;

static const UINT_PTR TIMER_SHOW = 0x4D51;
static const UINT_PTR TIMER_HIDE = 0x4D52;

static volatile LONG g_pendingShow   = 0;
static volatile int  g_pendingKiller = 0;
static volatile int  g_pendingVictim = 0;
static volatile LONG g_povDeaths     = 0;
static volatile LONG g_showCount     = 0;
static volatile LONG g_hideCount     = 0;

static void CancelTimers(void)
{
    if (g_hwnd)
    {
        KillTimer(g_hwnd, TIMER_SHOW);
        KillTimer(g_hwnd, TIMER_HIDE);
    }
}

static void V1DoShow(void)
{
    if (!g_eventMgr) return;
    int killer = g_pendingKiller;
    int victim = g_pendingVictim;
    FireShowEvent(killer, victim);
    LONG n = InterlockedIncrement(&g_showCount);
    Log("[v1 show] #%ld victim=%d killer=%d", n, victim, killer);
    if (g_cfgDwellMs > 0 && g_hwnd)
    {
        KillTimer(g_hwnd, TIMER_HIDE);
        SetTimer(g_hwnd, TIMER_HIDE, (UINT)g_cfgDwellMs, NULL);
    }
}

static void V1DoHide(void)
{
    FireHideEvent();
    LONG n = InterlockedIncrement(&g_hideCount);
    Log("[v1 hide] #%ld", n);
}

// ---------------------------------------------------------------- window timer

static LRESULT CALLBACK PovCardWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_TIMER)
    {
        if (wp == TIMER_SHOW)
        {
            KillTimer(hwnd, TIMER_SHOW);
            if (InterlockedExchange(&g_pendingShow, 0) != 0)
                V1DoShow();
            return 0;
        }
        if (wp == TIMER_HIDE)
        {
            KillTimer(hwnd, TIMER_HIDE);
            if (g_ep.state == 0 && InterlockedCompareExchange(&g_cardShown, 1, 1) != 0)
                V1DoHide();
            return 0;
        }
    }
    return CallWindowProcA(g_oldProc, hwnd, msg, wp, lp);
}

struct FindWndCtx
{
    DWORD pid;
    HWND  best;
    LONG  bestArea;
};

static BOOL CALLBACK EnumWndProc(HWND hwnd, LPARAM lp)
{
    FindWndCtx* ctx = (FindWndCtx*)lp;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != ctx->pid) return TRUE;
    if (!IsWindowVisible(hwnd)) return TRUE;

    char title[256];
    title[0] = 0;
    GetWindowTextA(hwnd, title, sizeof(title));

    RECT rc;
    if (!GetClientRect(hwnd, &rc)) return TRUE;
    LONG area = (rc.right - rc.left) * (rc.bottom - rc.top);

    if (strstr(title, "Global Offensive") || strstr(title, "Counter-Strike"))
    {
        ctx->best = hwnd;
        ctx->bestArea = 0x7fffffff;
        return FALSE;
    }
    if (title[0] && area > ctx->bestArea)
    {
        ctx->best = hwnd;
        ctx->bestArea = area;
    }
    return TRUE;
}

static void TryHookWindow(void)
{
    if (g_hwnd && IsWindow(g_hwnd) && g_oldProc)
        return;

    FindWndCtx ctx;
    ctx.pid = GetCurrentProcessId();
    ctx.best = NULL;
    ctx.bestArea = 0;
    EnumWindows(EnumWndProc, (LPARAM)&ctx);
    if (!ctx.best)
        return;

    LONG_PTR old = SetWindowLongPtrA(ctx.best, GWLP_WNDPROC, (LONG_PTR)PovCardWndProc);
    if (!old)
    {
        Log("[win] SetWindowLongPtr failed hwnd=%p err=%lu", ctx.best, GetLastError());
        return;
    }
    g_hwnd = ctx.best;
    g_oldProc = (WNDPROC)old;
    Log("[win] hooked hwnd=%p oldProc=%p", g_hwnd, g_oldProc);
}

// ---------------------------------------------------------------- game event listener

class CPovCardListener
{
public:
    virtual ~CPovCardListener() {}
    virtual void FireGameEvent(void* ev);
    virtual int  GetEventDebugID(void) { return 42; } // EVENT_DEBUG_ID_INIT
};

static CPovCardListener g_listener;

static bool BeginEpisode(int killer, int victim)
{
    if (!g_clientBase || !g_patchOk || !g_cfgHijack) return false;
    BYTE* P = GetLocalPlayerPtr();
    if (!P)
    {
        Log("[death] hijack skipped: local player ptr null");
        return false;
    }
    float now = CurTime();
    g_ep.killer = killer;
    g_ep.victim = victim;
    g_ep.deathCurtime = now;
    g_ep.holdEndCurtime = now + (float)g_cfgHoldMs * 0.001f; // camera hold window (default 3s)
    g_ep.deathTick = GetTickCount();
    g_ep.showCurtime = 0.0f;
    g_ep.showTick = 0;
    g_ep.forced = 0;
    g_ep.armed = 0;
    g_ep.lastMode = -999;
    g_ep.lastLogCurtime = -1000.0f;
    g_ep.rawMode = -999;
    g_ep.rawObs = 0xFFFFFFFFu;
    g_ep.rawValid = 0;
    g_povEntIndex = victim;
    g_povPlayer = P;
    g_holdLockLogged = 0;
    g_posStartApplied = 0; // v3.14: allow negative start-Y injection on the first PositionPanel
    g_slideLastCurtime = 0.0f; // v3.16: always reset the slide clock at death; native show path never reset it, so 2nd death in a session used the PREVIOUS death's curtime as baseline -> dx huge -> first step jumped near the bottom ("slides only a tiny bit")
    g_slideLastAlpha = 0.0f;
    g_ppYMin = 0x7FFFFFFF; g_ppYMax = -1;
    g_interpLastDt = -10.0f;
    g_interpLogCount = 0;
    InterlockedExchange(&g_holdPresent, 0);
    InterlockedExchange(&g_ep.state, 1);

    *(volatile BYTE*)(P + P_OFF_CANSHOW) = 1; // m_bCanShowFreezeFrameNow (real offset 0x3320)

    Log("[death] episode begin: P=%p entindex=%d isLocal=%d mode=%d hObs=0x%08X killerEnt=%d deathTime=%.3f curtime=%.3f hold=%.2fs -> canShow=1",
        P, *(int*)(P + P_OFF_ENTINDEX), *(BYTE*)(P + P_OFF_ISLOCAL), *(int*)(P + P_OFF_OBSMODE),
        *(DWORD*)(P + P_OFF_OBSTARGET), killer, *(float*)(P + P_OFF_DEATHTIME), now,
        (float)g_cfgHoldMs * 0.001f);
    return true;
}

void CPovCardListener::FireGameEvent(void* ev)
{
    if (!ev || !g_eventMgr || !g_engine)
        return;

    const char* name = ((FnGetName)VtEntry(ev, 0x04))(ev);
    if (!name) return;

    if (strcmp(name, "player_death") == 0)
    {
        int victimUid   = EvGetInt(ev, "userid", 0);
        int attackerUid = EvGetInt(ev, "attacker", 0);
        const char* wpn = EvGetString(ev, "weapon", "");
        if (!wpn) wpn = "";

        int victim   = EngineGetPlayerForUserID(victimUid);
        int attacker = EngineGetPlayerForUserID(attackerUid);
        int local    = (g_cfgPov > 0) ? g_cfgPov : EngineGetLocalPlayer();

        if (local <= 0 || victim != local)
            return; // not the POV player dying

        LONG n = InterlockedIncrement(&g_povDeaths);
        char wpnCopy[64];
        strncpy(wpnCopy, wpn, sizeof(wpnCopy) - 1);
        wpnCopy[sizeof(wpnCopy) - 1] = 0;
        wpnCopy[sizeof(wpnCopy) - 1] = 0;
        Log("[death] #%ld victim_uid=%d victimEnt=%d local=%d attacker_uid=%d killerEnt=%d wpn='%s' hijackCfg=%d patchOk=%d",
            n, victimUid, victim, local, attackerUid, attacker, wpnCopy, g_cfgHijack, g_patchOk ? 1 : 0);

        // if an old episode is still around (round restart without round_start?), close it first
        if (g_ep.state != 0)
        {
            Log("[death] previous episode still active -> closing");
            FireHideEvent();
            EndEpisode("new-death");
        }
        CancelTimers();
        InterlockedExchange(&g_pendingShow, 0);

        if (BeginEpisode(attacker, victim))
            return; // v2 path: everything else driven by snapshot + EpisodeTick

        // ---- legacy v1 path (hijack disabled or patch unavailable) ----
        g_pendingKiller = attacker;
        g_pendingVictim = victim;
        InterlockedExchange(&g_pendingShow, 1);
        if (g_hwnd && g_oldProc && IsWindow(g_hwnd))
        {
            KillTimer(g_hwnd, TIMER_SHOW);
            UINT delay = (UINT)(g_cfgShowDelay > 0 ? g_cfgShowDelay : 1);
            if (!SetTimer(g_hwnd, TIMER_SHOW, delay, NULL))
            {
                Log("[death] SetTimer failed err=%lu, firing inline", GetLastError());
                if (InterlockedExchange(&g_pendingShow, 0) != 0)
                    V1DoShow();
            }
        }
        else
        {
            Log("[death] window not hooked yet, firing inline");
            if (InterlockedExchange(&g_pendingShow, 0) != 0)
                V1DoShow();
        }
        return;
    }

    if (strcmp(name, "show_freezepanel") == 0)
    {
        InterlockedExchange(&g_cardShown, 1);
        LONG st = g_ep.state;
        if (st == 1)
        {
            g_ep.state = 2;
            g_ep.showCurtime = CurTime();
            g_ep.showTick = GetTickCount();
            g_slideLastCurtime = 0.0f; // v3.16: restart slide clock on every show (native path too)
            g_slideLastAlpha = 0.0f;
            g_ppYMin = 0x7FFFFFFF; g_ppYMax = -1;
            InterlockedExchange(&g_holdPresent, 1); // from now on present DEATHCAM view until hold ends
            Log("[event] show_freezepanel -> SHOWN (forced=%d mode=%d fstart=%.3f curtime=%.3f holdEnd=%.3f)",
                g_ep.forced, GetLocalPlayerPtr() ? *(int*)(GetLocalPlayerPtr() + P_OFF_OBSMODE) : -1,
                GetLocalPlayerPtr() ? *(float*)(GetLocalPlayerPtr() + P_OFF_FREEZE_TIME) : 0.0f,
                g_ep.showCurtime, g_ep.holdEndCurtime);
        }
        else if (st == 2)
        {
            Log("[event] show_freezepanel duplicate while SHOWN (forced=%d)", g_ep.forced);
        }
        else
        {
            Log("[event] show_freezepanel observed (no episode active)");
        }
        return;
    }

    if (strcmp(name, "hide_freezepanel") == 0)
    {
        InterlockedExchange(&g_cardShown, 0);
        CancelTimers();
        if (g_ep.state != 0)
        {
            // While holding (g_holdPresent=1) our GetObserverMode hook keeps
            // PostDataUpdate from firing hide, so this should only be seen at
            // hold-end (fired by ourselves) or during the pre-show window.
            Log("[event] hide_freezepanel during episode (hold=%ld state=%ld) - camera hold continues",
                (long)g_holdPresent, (long)g_ep.state);
        }
        else
        {
            Log("[event] hide_freezepanel observed (no episode active)");
        }
        return;
    }

    if (strcmp(name, "round_start") == 0)
    {
        if (g_ep.state != 0)
        {
            Log("[event] round_start -> force hide & end episode");
            FireHideEvent();
            EndEpisode("round_start");
        }
        if (g_cfgHideRound && g_ep.state == 0 && InterlockedCompareExchange(&g_cardShown, 1, 1) != 0)
        {
            Log("[event] round_start -> hide card (v1)");
            CancelTimers();
            V1DoHide();
        }
        return;
    }

    if (strcmp(name, "player_spawn") == 0)
    {
        int uid = EvGetInt(ev, "userid", 0);
        int ent = EngineGetPlayerForUserID(uid);
        int local = (g_cfgPov > 0) ? g_cfgPov : EngineGetLocalPlayer();
        if (local > 0 && ent == local)
        {
            if (g_ep.state != 0)
            {
                Log("[event] player_spawn(local) -> force hide & end episode");
                FireHideEvent();
                EndEpisode("player_spawn");
            }
            if (InterlockedCompareExchange(&g_cardShown, 1, 1) != 0)
            {
                Log("[event] player_spawn(local) -> hide card (v1)");
                CancelTimers();
                V1DoHide();
            }
        }
        return;
    }
}

// ---------------------------------------------------------------- init thread

static bool TryRegisterListeners(void)
{
    if (!g_eventMgr) return false;

    bool okDeath = ((FnAddListener)VtEntry(g_eventMgr, 0x0c))(g_eventMgr, &g_listener, "player_death", 0);
    if (!okDeath)
        return false;

    ((FnAddListener)VtEntry(g_eventMgr, 0x0c))(g_eventMgr, &g_listener, "round_start", 0);
    ((FnAddListener)VtEntry(g_eventMgr, 0x0c))(g_eventMgr, &g_listener, "player_spawn", 0);
    bool okShow = ((FnAddListener)VtEntry(g_eventMgr, 0x0c))(g_eventMgr, &g_listener, "show_freezepanel", 0);
    bool okHide = ((FnAddListener)VtEntry(g_eventMgr, 0x0c))(g_eventMgr, &g_listener, "hide_freezepanel", 0);
    Log("[init] AddListener player_death=1 (+round_start,+player_spawn), show_freezepanel=%d hide_freezepanel=%d, localPlayer=%d",
        okShow ? 1 : 0, okHide ? 1 : 0, EngineGetLocalPlayer());
    return true;
}

static DWORD WINAPI InitThread(LPVOID)
{
    ReadIni();
    {
        int sh = GetSystemMetrics(SM_CYSCREEN);
        if (sh <= 0) sh = 1080;
        g_negStartY = -(LONG)((sh * 15) / 100); // start 15% of screen height above the top edge
        Log("[slide] negStartY=%ld px (screenH=%d)", (long)g_negStartY, sh);
    }
    g_hookSlideDur = (float)g_cfgSlideMs * 0.001f;
    Log("==== myafx_povcard %s loaded: pid=%lu dll=%s ====", MYAFX_VERSION, GetCurrentProcessId(), g_szDllPath);
    Log("[ini] pov=%d hijack=%d holdMs=%d slideMs=%d fallbackShowMs=%d watchdogMs=%d dwellMs=%d showDelayMs=%d hideOnRoundStart=%d",
        g_cfgPov, g_cfgHijack, g_cfgHoldMs, g_cfgSlideMs, g_cfgFallbackShowMs, g_cfgWatchdogMs, g_cfgDwellMs, g_cfgShowDelay, g_cfgHideRound);

    bool loggedIfaces = false, loggedWaitGame = false;
    for (;;)
    {
        if (!g_clientBase)
        {
            HMODULE hCli = GetModuleHandleA("client.dll");
            if (hCli)
                g_clientBase = (BYTE*)hCli;
        }
        if (!g_engine)
        {
            HMODULE hEng = GetModuleHandleA("engine.dll");
            if (hEng)
            {
                CreateInterfaceFn ci = (CreateInterfaceFn)GetProcAddress(hEng, "CreateInterface");
                if (ci) g_engine = ci("VEngineClient014", NULL);
            }
        }
        if (!g_eventMgr)
        {
            const char* mods[2] = { "engine.dll", "client.dll" };
            for (int i = 0; i < 2 && !g_eventMgr; ++i)
            {
                HMODULE hm = GetModuleHandleA(mods[i]);
                if (!hm) continue;
                CreateInterfaceFn ci = (CreateInterfaceFn)GetProcAddress(hm, "CreateInterface");
                if (!ci) continue;
                g_eventMgr = ci("GAMEEVENTSMANAGER002", NULL);
            }
        }
        if (g_engine && g_eventMgr && !loggedIfaces)
        {
            loggedIfaces = true;
            Log("[init] engine=%p eventMgr=%p client=%p", g_engine, g_eventMgr, g_clientBase);
        }
        if (g_clientBase && !g_patchTried)
            TryApplyFsnPatch();
        if (g_clientBase && !g_renderHookTried)
            TryHookRender();
        if (g_clientBase && !g_obsHooksTried)
            TryHookObserverFuncs();
        if (g_eventMgr && !g_evtHookTried)
            TryHookEventMgr();
        if (g_clientBase && !g_ppHookTried)
        {
            TryHookPositionPanelCounter();
            TryInstallSlideHooks();
        }

        if (!g_hwnd || !IsWindow(g_hwnd))
            TryHookWindow();

        if (g_engine && g_eventMgr)
        {
            int lp = EngineGetLocalPlayer();
            if (lp > 0)
            {
                if (TryRegisterListeners())
                    break;
            }
            else if (!loggedWaitGame)
            {
                loggedWaitGame = true;
                Log("[init] waiting for in-game POV (localPlayer=%d)...", lp);
            }
        }
        Sleep(250);
    }

    // watchdog: keep window subclass alive; safety release of the hijack
    for (;;)
    {
        if (!g_hwnd || !IsWindow(g_hwnd))
        {
            g_hwnd = NULL;
            g_oldProc = NULL;
            TryHookWindow();
        }
        if (g_ep.state != 0)
        {
            DWORD nowT = GetTickCount();
            bool stuckShown = g_ep.showTick && (DWORD)(nowT - g_ep.showTick) > (DWORD)g_cfgWatchdogMs + 2000u;
            bool stuckAny   = g_ep.deathTick && (DWORD)(nowT - g_ep.deathTick) > (DWORD)g_cfgWatchdogMs + 4000u;
            if (stuckShown || stuckAny)
            {
                Log("[watchdog-thread] episode stuck (state=%d armed=%d) -> release hijack",
                    g_ep.state, g_ep.armed);
                InterlockedExchange(&g_ep.state, 0);
                g_ep.armed = 0;
                InterlockedExchange(&g_holdPresent, 0);
                g_povPlayer = NULL;
                InterlockedExchange(&g_hijack, 0);
                if (g_clientBase && g_engine)
                {
                    BYTE real = EngineIsHLTV() ? 1 : 0;
                    *(volatile BYTE*)(g_clientBase + RVA_G_HLTV) = real;
                }
            }
        }
        Sleep(1000);
    }
    return 0;
}

// ---------------------------------------------------------------- DllMain

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        g_hSelf = hModule;
        DisableThreadLibraryCalls(hModule);
        InitializeCriticalSection(&g_logCs);

        GetModuleFileNameA(hModule, g_szDllPath, MAX_PATH);
        strncpy(g_szIniPath, g_szDllPath, MAX_PATH - 1);
        g_szIniPath[MAX_PATH - 1] = 0;
        strncpy(g_szLogPath, g_szDllPath, MAX_PATH - 1);
        g_szLogPath[MAX_PATH - 1] = 0;
        char* dot = strrchr(g_szIniPath, '.'); if (dot) strcpy(dot, ".ini"); else strcat(g_szIniPath, ".ini");
        dot = strrchr(g_szLogPath, '.');        if (dot) strcpy(dot, ".log"); else strcat(g_szLogPath, ".log");

        HANDLE th = CreateThread(NULL, 0, InitThread, NULL, 0, NULL);
        if (th) CloseHandle(th);
    }
    return TRUE;
}
