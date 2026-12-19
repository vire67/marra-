/* EchoGuard 0.0.1 - native C/Win32.
   Purpose: viewers hear the opened app/game in the Discord share;
   your voice reaches them once via the voice room, not duplicated
   inside the share. User-mode only: no injection, hooks, drivers,
   admin, network, or recording. Documented Core Audio APIs only. */
#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <mmdeviceapi.h>
#include <audiopolicy.h>
#include <functiondiscoverykeys_devpkey.h>
#include <propvarutil.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "core.h"

/* ---------- palette (contrast-checked vs C# build) ---------- */
#define C_BG      RGB(10,10,11)
#define C_SIDEBAR RGB(14,14,16)
#define C_CARD    RGB(23,23,26)
#define C_CARD2   RGB(30,30,34)
#define C_BORDER  RGB(52,52,58)
#define C_TEXT    RGB(242,242,242)
#define C_SUB     RGB(184,184,190)
#define C_FAINT   RGB(140,140,148)
#define C_GREEN   RGB(62,207,142)
#define C_GREEN_BG RGB(16,46,33)
#define C_RED     RGB(255,107,107)
#define C_RED_BG  RGB(56,24,24)
#define C_AMBER   RGB(255,196,86)
#define C_AMBER_BG RGB(58,44,16)
#define C_ACCENT_TXT RGB(8,26,18)

#define MAX_EP 64
#define MAX_SESS 160
#define WM_TRAY (WM_APP + 1)
#define TIMER_SCAN 1

typedef struct {
    char id[512];
    wchar_t name[256];
    EgFlow flow;
    EgChannel channel;
    EgVirtualKind vkind;
    int def_console, def_comm;
} Endpoint;

static Endpoint g_eps[MAX_EP];
static int g_ep_count = 0;
static EgSession g_sess[MAX_SESS];
static wchar_t g_sess_epname[MAX_SESS][256];
static int g_sess_count = 0;
static wchar_t g_status[256] = L"";
static int g_demo = 0;

static HWND g_hwnd = NULL;
static HINSTANCE g_inst = NULL;
static int g_page = 0;              /* 0 home 1 diag 2 settings 3 about */
static int g_scroll[4] = {0,0,0,0};
static int g_content_h[4] = {0,0,0,0};
static int g_protection = 0;
static EgMode g_mode = EG_MODE_AUTO;
static int g_lang_ar = 1;
static int g_startup = 0;
static int g_close_tray = 1;
static int g_seen_intro = 0;
static NOTIFYICONDATAW g_nid;
static int g_tray_added = 0;
static wchar_t g_asked_key[1100] = L"";

#define L(ar, en) (g_lang_ar ? (ar) : (en))

/* ---------- small helpers ---------- */
static void wide_to_utf8(const wchar_t *w, char *out, int out_size) {
    if (!w) { out[0] = 0; return; }
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, out, out_size, NULL, NULL);
    if (n <= 0) out[0] = 0;
}
static void utf8_to_wide(const char *s, wchar_t *out, int out_chars) {
    if (!s) { out[0] = 0; return; }
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, out, out_chars);
    if (n <= 0) out[0] = 0;
}
static void app_dir(wchar_t *out, int chars) {
    wchar_t base[MAX_PATH];
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL, 0, base)))
        wcscpy_s(base, MAX_PATH, L".");
    _snwprintf_s(out, chars, _TRUNCATE, L"%s\\EchoGuard", base);
    CreateDirectoryW(out, NULL);
}
static void app_file(const wchar_t *name, wchar_t *out, int chars) {
    wchar_t dir[MAX_PATH];
    app_dir(dir, MAX_PATH);
    _snwprintf_s(out, chars, _TRUNCATE, L"%s\\%s", dir, name);
}
static void log_line(const char *msg) {
    wchar_t path[MAX_PATH];
    app_file(L"echoguard.log", path, MAX_PATH);
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (GetFileAttributesExW(path, GetFileExInfoStandard, &fad)
        && fad.nFileSizeLow > 256 * 1024 && fad.nFileSizeHigh == 0)
        DeleteFileW(path); /* bounded log */
    FILE *f = _wfopen(path, L"a");
    if (!f) return;
    SYSTEMTIME st; GetLocalTime(&st);
    fprintf(f, "%04d-%02d-%02d %02d:%02d:%02d %s\n",
            st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, msg);
    fclose(f);
}

/* ---------- settings ---------- */
static void settings_save(void) {
    wchar_t path[MAX_PATH];
    app_file(L"settings-native.txt", path, MAX_PATH);
    FILE *f = _wfopen(path, L"w");
    if (!f) return;
    fprintf(f, "protection=%d\nmode=%d\nlang_ar=%d\nclose_tray=%d\nseen_intro=%d\n",
            g_protection, (int)g_mode, g_lang_ar, g_close_tray, g_seen_intro);
    fclose(f);
}
static void settings_load(void) {
    wchar_t path[MAX_PATH];
    app_file(L"settings-native.txt", path, MAX_PATH);
    FILE *f = _wfopen(path, L"r");
    if (f) {
        char line[128];
        while (fgets(line, sizeof line, f)) {
            int v;
            if (sscanf(line, "protection=%d", &v) == 1) g_protection = !!v;
            else if (sscanf(line, "mode=%d", &v) == 1 && v >= 0 && v <= 2) g_mode = (EgMode)v;
            else if (sscanf(line, "lang_ar=%d", &v) == 1) g_lang_ar = !!v;
            else if (sscanf(line, "close_tray=%d", &v) == 1) g_close_tray = !!v;
            else if (sscanf(line, "seen_intro=%d", &v) == 1) g_seen_intro = !!v;
        }
        fclose(f);
    }
    HKEY hk;
    g_startup = 0;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_READ, &hk) == ERROR_SUCCESS) {
        wchar_t buf[MAX_PATH]; DWORD sz = sizeof buf;
        if (RegQueryValueExW(hk, L"Marra", NULL, NULL, (BYTE *)buf, &sz) == ERROR_SUCCESS)
            g_startup = 1;
        RegCloseKey(hk);
    }
}
static void startup_set(int on) {
    HKEY hk;
    if (RegCreateKeyExW(HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, NULL, 0,
            KEY_WRITE, NULL, &hk, NULL) != ERROR_SUCCESS) return;
    if (on) {
        wchar_t exe[MAX_PATH], cmd[MAX_PATH + 16];
        GetModuleFileNameW(NULL, exe, MAX_PATH);
        _snwprintf_s(cmd, MAX_PATH + 16, _TRUNCATE, L"\"%s\" --background", exe);
        RegSetValueExW(hk, L"Marra", 0, REG_SZ, (BYTE *)cmd,
                       (DWORD)((wcslen(cmd) + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteValueW(hk, L"Marra");
    }
    RegCloseKey(hk);
    g_startup = on;
}

/* ---------- audio engine (Core Audio COM) ---------- */
static void process_info(DWORD pid, char *name_out, int name_sz, char *path_out, int path_sz) {
    name_out[0] = 0; path_out[0] = 0;
    if (!pid) return;
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return;
    wchar_t path[MAX_PATH]; DWORD sz = MAX_PATH;
    if (QueryFullProcessImageNameW(h, 0, path, &sz)) {
        wide_to_utf8(path, path_out, path_sz);
        wchar_t *base = wcsrchr(path, L'\\');
        wide_to_utf8(base ? base + 1 : path, name_out, name_sz);
    }
    CloseHandle(h);
}

static void scan_endpoint_sessions(IMMDevice *dev, const Endpoint *ep) {
    IAudioSessionManager2 *mgr = NULL;
    if (FAILED(IMMDevice_Activate(dev, &IID_IAudioSessionManager2, CLSCTX_ALL, NULL, (void **)&mgr)) || !mgr)
        return;
    IAudioSessionEnumerator *en = NULL;
    if (SUCCEEDED(IAudioSessionManager2_GetSessionEnumerator(mgr, &en)) && en) {
        int count = 0;
        IAudioSessionEnumerator_GetCount(en, &count);
        for (int i = 0; i < count && g_sess_count < MAX_SESS; i++) {
            IAudioSessionControl *ctl = NULL;
            if (FAILED(IAudioSessionEnumerator_GetSession(en, i, &ctl)) || !ctl) continue;
            IAudioSessionControl2 *ctl2 = NULL;
            EgSession *s = &g_sess[g_sess_count];
            memset(s, 0, sizeof *s);
            strcpy_s(s->endpoint_id, sizeof s->endpoint_id, ep->id);
            wide_to_utf8(ep->name, s->endpoint_name, sizeof s->endpoint_name);
            s->flow = ep->flow; s->channel = ep->channel; s->vkind = ep->vkind;
            s->volume = 1.0f;
            AudioSessionState st = AudioSessionStateInactive;
            IAudioSessionControl_GetState(ctl, &st);
            s->state = (int)st;
            if (SUCCEEDED(IAudioSessionControl_QueryInterface(ctl, &IID_IAudioSessionControl2, (void **)&ctl2)) && ctl2) {
                DWORD pid = 0;
                IAudioSessionControl2_GetProcessId(ctl2, &pid);
                s->pid = pid;
                LPWSTR sid = NULL;
                if (SUCCEEDED(IAudioSessionControl2_GetSessionIdentifier(ctl2, &sid)) && sid) {
                    wide_to_utf8(sid, s->session_id, sizeof s->session_id);
                    CoTaskMemFree(sid);
                }
                HRESULT hr_sys = IAudioSessionControl2_IsSystemSoundsSession(ctl2);
                s->is_system_sounds = (hr_sys == S_OK);
                IAudioSessionControl2_Release(ctl2);
            }
            ISimpleAudioVolume *vol = NULL;
            if (SUCCEEDED(IAudioSessionControl_QueryInterface(ctl, &IID_ISimpleAudioVolume, (void **)&vol)) && vol) {
                BOOL muted = FALSE; float v = 1.0f;
                if (SUCCEEDED(ISimpleAudioVolume_GetMute(vol, &muted))) s->is_muted = !!muted;
                if (SUCCEEDED(ISimpleAudioVolume_GetMasterVolume(vol, &v))) s->volume = v;
                ISimpleAudioVolume_Release(vol);
            }
            char path[1024];
            process_info((DWORD)s->pid, s->process_name, sizeof s->process_name, path, sizeof path);
            s->is_discord = eg_is_discord_process(s->process_name, path);
            wcscpy_s(g_sess_epname[g_sess_count], 256, ep->name);
            g_sess_count++;
            IAudioSessionControl_Release(ctl);
        }
        IAudioSessionEnumerator_Release(en);
    }
    IAudioSessionManager2_Release(mgr);
}

static void default_id(IMMDeviceEnumerator *en, EDataFlow flow, ERole role, char *out, int sz) {
    out[0] = 0;
    IMMDevice *dev = NULL;
    if (SUCCEEDED(IMMDeviceEnumerator_GetDefaultAudioEndpoint(en, flow, role, &dev)) && dev) {
        LPWSTR id = NULL;
        if (SUCCEEDED(IMMDevice_GetId(dev, &id)) && id) {
            wide_to_utf8(id, out, sz);
            CoTaskMemFree(id);
        }
        IMMDevice_Release(dev);
    }
}

static void scan_flow(IMMDeviceEnumerator *en, EDataFlow flow,
                      const char *def_console, const char *def_comm) {
    IMMDeviceCollection *col = NULL;
    if (FAILED(IMMDeviceEnumerator_EnumAudioEndpoints(en, flow, DEVICE_STATE_ACTIVE, &col)) || !col)
        return;
    UINT count = 0;
    IMMDeviceCollection_GetCount(col, &count);
    for (UINT i = 0; i < count && g_ep_count < MAX_EP; i++) {
        IMMDevice *dev = NULL;
        if (FAILED(IMMDeviceCollection_Item(col, i, &dev)) || !dev) continue;
        Endpoint *ep = &g_eps[g_ep_count];
        memset(ep, 0, sizeof *ep);
        ep->flow = flow == eRender ? EG_FLOW_RENDER : EG_FLOW_CAPTURE;
        LPWSTR id = NULL;
        if (SUCCEEDED(IMMDevice_GetId(dev, &id)) && id) {
            wide_to_utf8(id, ep->id, sizeof ep->id);
            CoTaskMemFree(id);
        }
        IPropertyStore *props = NULL;
        if (SUCCEEDED(IMMDevice_OpenPropertyStore(dev, STGM_READ, &props)) && props) {
            PROPVARIANT pv; PropVariantInit(&pv);
            if (SUCCEEDED(IPropertyStore_GetValue(props, &PKEY_Device_FriendlyName, &pv))
                && pv.vt == VT_LPWSTR && pv.pwszVal)
                wcscpy_s(ep->name, 256, pv.pwszVal);
            PropVariantClear(&pv);
            IPropertyStore_Release(props);
        }
        if (!ep->name[0]) wcscpy_s(ep->name, 256, L"(بدون اسم)");
        char name_utf8[512];
        wide_to_utf8(ep->name, name_utf8, sizeof name_utf8);
        eg_classify_endpoint(name_utf8, &ep->channel, &ep->vkind);
        ep->def_console = def_console[0] && strcmp(ep->id, def_console) == 0;
        ep->def_comm = def_comm[0] && strcmp(ep->id, def_comm) == 0;
        g_ep_count++;
        scan_endpoint_sessions(dev, ep);
        IMMDevice_Release(dev);
    }
    IMMDeviceCollection_Release(col);
}

static void demo_data(void) {
    /* Only with --demo-data (UI screenshots under Wine). Never in normal use. */
    struct { const wchar_t *name; EgFlow flow; int defc; } eps[] = {
        { L"SteelSeries Sonar - Game (SteelSeries Sonar Virtual Audio Device)", EG_FLOW_RENDER, 1 },
        { L"SteelSeries Sonar - Chat (SteelSeries Sonar Virtual Audio Device)", EG_FLOW_RENDER, 0 },
        { L"SteelSeries Sonar - Media (SteelSeries Sonar Virtual Audio Device)", EG_FLOW_RENDER, 0 },
        { L"SteelSeries Sonar - Microphone (SteelSeries Sonar Virtual Audio Device)", EG_FLOW_RENDER, 0 },
        { L"Speakers (FiiO K11)", EG_FLOW_RENDER, 0 },
        { L"SteelSeries Sonar - Microphone (SteelSeries Sonar Virtual Audio Device)", EG_FLOW_CAPTURE, 1 },
    };
    for (int i = 0; i < 6; i++) {
        Endpoint *ep = &g_eps[g_ep_count++];
        memset(ep, 0, sizeof *ep);
        snprintf(ep->id, sizeof ep->id, "demo-ep-%d", i);
        wcscpy_s(ep->name, 256, eps[i].name);
        ep->flow = eps[i].flow; ep->def_console = eps[i].defc;
        char n[512]; wide_to_utf8(ep->name, n, sizeof n);
        eg_classify_endpoint(n, &ep->channel, &ep->vkind);
    }
    struct { int ep; const char *proc; int discord; int muted; } ss[] = {
        { 3, "Discord.exe", 1, 1 }, { 2, "Discord.exe", 1, 0 },
        { 1, "Discord.exe", 1, 0 }, { 0, "game.exe", 0, 0 },
        { 5, "Discord.exe", 1, 0 },
    };
    for (int i = 0; i < 5; i++) {
        EgSession *s = &g_sess[g_sess_count];
        memset(s, 0, sizeof *s);
        Endpoint *ep = &g_eps[ss[i].ep];
        strcpy_s(s->endpoint_id, sizeof s->endpoint_id, ep->id);
        snprintf(s->session_id, sizeof s->session_id, "demo-sid-%d", i);
        wide_to_utf8(ep->name, s->endpoint_name, sizeof s->endpoint_name);
        strcpy_s(s->process_name, sizeof s->process_name, ss[i].proc);
        s->pid = ss[i].discord ? 3012 : 5210;
        s->flow = ep->flow; s->channel = ep->channel; s->vkind = ep->vkind;
        s->is_discord = ss[i].discord; s->state = 1; s->is_muted = ss[i].muted; s->volume = 1.0f;
        wcscpy_s(g_sess_epname[g_sess_count], 256, ep->name);
        g_sess_count++;
    }
}

static void scan_all(void) {
    g_ep_count = 0; g_sess_count = 0;
    if (g_demo) { demo_data(); return; }
    IMMDeviceEnumerator *en = NULL;
    HRESULT hr = CoCreateInstance(&CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL,
                                  &IID_IMMDeviceEnumerator, (void **)&en);
    if (FAILED(hr) || !en) {
        wcscpy_s(g_status, 256, L(L"تعذّر الوصول لأجهزة الصوت في ويندوز.",
                                   L"Could not access Windows audio devices."));
        log_line("scan: MMDeviceEnumerator failed");
        return;
    }
    char def_r[512], def_rc[512], def_c[512];
    default_id(en, eRender, eConsole, def_r, sizeof def_r);
    default_id(en, eRender, eCommunications, def_rc, sizeof def_rc);
    default_id(en, eCapture, eConsole, def_c, sizeof def_c);
    scan_flow(en, eRender, def_r, def_rc);
    scan_flow(en, eCapture, def_c, "");
    IMMDeviceEnumerator_Release(en);
}

/* Set mute on the exact session (endpoint + session id + pid triple).
   Re-enumerates live; never touches a near-match. Returns 1 on success. */
static int set_session_mute(const char *endpoint_id, const char *session_id,
                            unsigned long pid, int mute) {
    if (g_demo) return 1;
    IMMDeviceEnumerator *en = NULL;
    if (FAILED(CoCreateInstance(&CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL,
                                &IID_IMMDeviceEnumerator, (void **)&en)) || !en)
        return 0;
    int done = 0;
    wchar_t wep[512];
    utf8_to_wide(endpoint_id, wep, 512);
    IMMDevice *dev = NULL;
    if (SUCCEEDED(IMMDeviceEnumerator_GetDevice(en, wep, &dev)) && dev) {
        IAudioSessionManager2 *mgr = NULL;
        if (SUCCEEDED(IMMDevice_Activate(dev, &IID_IAudioSessionManager2, CLSCTX_ALL, NULL, (void **)&mgr)) && mgr) {
            IAudioSessionEnumerator *sen = NULL;
            if (SUCCEEDED(IAudioSessionManager2_GetSessionEnumerator(mgr, &sen)) && sen) {
                int count = 0;
                IAudioSessionEnumerator_GetCount(sen, &count);
                for (int i = 0; i < count && !done; i++) {
                    IAudioSessionControl *ctl = NULL;
                    if (FAILED(IAudioSessionEnumerator_GetSession(sen, i, &ctl)) || !ctl) continue;
                    IAudioSessionControl2 *ctl2 = NULL;
                    if (SUCCEEDED(IAudioSessionControl_QueryInterface(ctl, &IID_IAudioSessionControl2, (void **)&ctl2)) && ctl2) {
                        DWORD spid = 0; LPWSTR sid = NULL;
                        IAudioSessionControl2_GetProcessId(ctl2, &spid);
                        char sid_utf8[512] = "";
                        if (SUCCEEDED(IAudioSessionControl2_GetSessionIdentifier(ctl2, &sid)) && sid) {
                            wide_to_utf8(sid, sid_utf8, sizeof sid_utf8);
                            CoTaskMemFree(sid);
                        }
                        if (eg_triple_match(endpoint_id, session_id, pid,
                                            endpoint_id, sid_utf8, spid)) {
                            ISimpleAudioVolume *vol = NULL;
                            if (SUCCEEDED(IAudioSessionControl_QueryInterface(ctl, &IID_ISimpleAudioVolume, (void **)&vol)) && vol) {
                                GUID ctx = {0};
                                done = SUCCEEDED(ISimpleAudioVolume_SetMute(vol, mute ? TRUE : FALSE, &ctx));
                                ISimpleAudioVolume_Release(vol);
                            }
                        }
                        IAudioSessionControl2_Release(ctl2);
                    }
                    IAudioSessionControl_Release(ctl);
                }
                IAudioSessionEnumerator_Release(sen);
            }
            IAudioSessionManager2_Release(mgr);
        }
        IMMDevice_Release(dev);
    }
    IMMDeviceEnumerator_Release(en);
    return done;
}

/* ---------- journal (owned changes, written BEFORE mutating) ---------- */
static int journal_load(EgJournalEntry *out, int max) {
    wchar_t path[MAX_PATH];
    app_file(L"changes-native.txt", path, MAX_PATH);
    FILE *f = _wfopen(path, L"r");
    if (!f) return 0;
    int n = 0;
    char line[1400];
    while (n < max && fgets(line, sizeof line, f))
        if (eg_journal_parse(line, &out[n])) n++;
    fclose(f);
    return n;
}
static void journal_append(const EgSession *s) {
    EgJournalEntry existing[32];
    int n = journal_load(existing, 32);
    for (int i = 0; i < n; i++)
        if (eg_triple_match(existing[i].endpoint_id, existing[i].session_id, existing[i].pid,
                            s->endpoint_id, s->session_id, s->pid))
            return; /* already owned; keep original state */
    EgJournalEntry e; memset(&e, 0, sizeof e);
    e.pid = s->pid; e.original_muted = s->is_muted;
    strcpy_s(e.endpoint_id, sizeof e.endpoint_id, s->endpoint_id);
    strcpy_s(e.session_id, sizeof e.session_id, s->session_id);
    char buf[1400];
    if (eg_journal_format(&e, buf, sizeof buf) < 0) return;
    wchar_t path[MAX_PATH];
    app_file(L"changes-native.txt", path, MAX_PATH);
    FILE *f = _wfopen(path, L"a");
    if (f) { fputs(buf, f); fclose(f); }
}
static int journal_count(void) {
    EgJournalEntry tmp[32];
    return journal_load(tmp, 32);
}
static void restore_owned(void) {
    EgJournalEntry entries[32];
    int n = journal_load(entries, 32);
    for (int i = 0; i < n; i++)
        set_session_mute(entries[i].endpoint_id, entries[i].session_id,
                         entries[i].pid, entries[i].original_muted);
    wchar_t path[MAX_PATH];
    app_file(L"changes-native.txt", path, MAX_PATH);
    DeleteFileW(path);
    if (n) log_line("restored owned changes");
}

/* Apply protection plan to current snapshot. */
static void apply_protection(void) {
    if (!g_protection) return;
    for (int i = 0; i < g_sess_count; i++) {
        EgSession *s = &g_sess[i];
        int action = eg_plan_action(s, g_mode, g_protection);
        if (action == 0) continue;
        if (action == 2) {
            wchar_t key[1100];
            _snwprintf_s(key, 1100, _TRUNCATE, L"%hs|%hs", s->endpoint_id, s->session_id);
            if (wcscmp(key, g_asked_key) == 0) continue;
            wcscpy_s(g_asked_key, 1100, key);
            int r = MessageBoxW(g_hwnd,
                L(L"لقينا مسار تكرار محتمل: جلسة ديسكورد على مخرج مايك Sonar.\nنكتم ذي الجلسة وحدها؟ مايكك وصوت اللعبة والروم ما ينلمسون.",
                  L"Possible echo path: Discord session on Sonar Microphone playback.\nMute only that session? Your mic, game audio and voice room stay untouched."),
                L"Marra", MB_YESNO | MB_ICONQUESTION | MB_TOPMOST);
            if (r != IDYES) continue;
        }
        journal_append(s); /* before mutating */
        if (set_session_mute(s->endpoint_id, s->session_id, s->pid, 1)) {
            s->is_muted = 1;
            log_line("muted echo-path session");
            wcscpy_s(g_status, 256, L(L"مسار التكرار موقوف. صوتك بالروم مرة وحدة.",
                                       L"Echo path stopped. Your voice is in the room once."));
        } else {
            log_line("mute failed");
        }
    }
}

/* ---------- UI drawing ---------- */
enum {
    HIT_NONE = 0, HIT_NAV0, HIT_NAV1, HIT_NAV2, HIT_NAV3,
    HIT_TOGGLE_PROT, HIT_MODE0, HIT_MODE1, HIT_MODE2,
    HIT_RESTORE, HIT_RESCAN, HIT_SET_PROT, HIT_SET_STARTUP,
    HIT_SET_LANG, HIT_SET_TRAY, HIT_OPEN_FOLDER
};
typedef struct { RECT rc; int id; } Hit;
static Hit g_hits[64];
static int g_hit_count = 0;
static void add_hit(int x, int y, int w, int h, int id) {
    if (g_hit_count >= 64) return;
    g_hits[g_hit_count].rc = (RECT){x, y, x + w, y + h};
    g_hits[g_hit_count].id = id;
    g_hit_count++;
}

static HFONT font_face(int size, int bold, const wchar_t *face) {
    return CreateFontW(-size, 0, 0, 0, bold ? FW_SEMIBOLD : FW_NORMAL,
                       FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                       OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                       CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, face);
}
static HFONT font(int size, int bold) { return font_face(size, bold, L"Segoe UI"); }
static void fill_round(HDC dc, RECT rc, int radius, COLORREF fill, COLORREF border) {
    HBRUSH br = CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_SOLID, 1, border);
    HGDIOBJ ob = SelectObject(dc, br), op = SelectObject(dc, pen);
    RoundRect(dc, rc.left, rc.top, rc.right, rc.bottom, radius, radius);
    SelectObject(dc, ob); SelectObject(dc, op);
    DeleteObject(br); DeleteObject(pen);
}
static void fill_rect_c(HDC dc, RECT rc, COLORREF fill) {
    HBRUSH br = CreateSolidBrush(fill);
    FillRect(dc, &rc, br);
    DeleteObject(br);
}
/* Text: Arabic right-aligned RTL; English left. Returns height used. */
static int text(HDC dc, const wchar_t *s, int x, int y, int w, int size,
                COLORREF color, int bold, int wrap) {
    HFONT f = font(size, bold);
    HGDIOBJ of = SelectObject(dc, f);
    SetTextColor(dc, color);
    SetBkMode(dc, TRANSPARENT);
    RECT rc = {x, y, x + w, y + 400};
    UINT flags = DT_NOPREFIX | (wrap ? DT_WORDBREAK : DT_SINGLELINE | DT_END_ELLIPSIS);
    if (g_lang_ar) flags |= DT_RIGHT | DT_RTLREADING;
    else flags |= DT_LEFT;
    int h = DrawTextW(dc, s, -1, &rc, flags | DT_CALCRECT);
    rc.left = x; rc.right = x + w; rc.bottom = rc.top + h;
    DrawTextW(dc, s, -1, &rc, flags);
    SelectObject(dc, of);
    DeleteObject(f);
    return h;
}
static int text_ltr(HDC dc, const wchar_t *s, int x, int y, int w, int size,
                    COLORREF color, int bold) {
    HFONT f = font_face(size, bold, L"DejaVu Sans");
    HGDIOBJ of = SelectObject(dc, f);
    SetTextColor(dc, color);
    SetBkMode(dc, TRANSPARENT);
    RECT rc = {x, y, x + w, y + 60};
    UINT flags = DT_NOPREFIX | DT_SINGLELINE | DT_END_ELLIPSIS
               | (g_lang_ar ? DT_RIGHT : DT_LEFT);
    int h = DrawTextW(dc, s, -1, &rc, flags | DT_CALCRECT);
    rc.left = x; rc.right = x + w; rc.bottom = rc.top + h;
    DrawTextW(dc, s, -1, &rc, flags);
    SelectObject(dc, of);
    DeleteObject(f);
    return h;
}
static void dot(HDC dc, int cx, int cy, int r, COLORREF color) {
    HBRUSH br = CreateSolidBrush(color);
    HPEN pen = CreatePen(PS_SOLID, 1, color);
    HGDIOBJ ob = SelectObject(dc, br), op = SelectObject(dc, pen);
    Ellipse(dc, cx - r, cy - r, cx + r, cy + r);
    SelectObject(dc, ob); SelectObject(dc, op);
    DeleteObject(br); DeleteObject(pen);
}
/* Toggle switch; in RTL it sits at the left end of its row. */
static void draw_toggle(HDC dc, int x, int y, int on, int hit_id) {
    RECT rc = {x, y, x + 52, y + 28};
    fill_round(dc, rc, 28, on ? C_GREEN : C_CARD2, on ? C_GREEN : C_BORDER);
    int cx = on ? (g_lang_ar ? x + 14 : x + 38) : (g_lang_ar ? x + 38 : x + 14);
    dot(dc, cx, y + 14, 10, on ? C_ACCENT_TXT : C_SUB);
    if (hit_id) add_hit(x - 4, y - 4, 60, 36, hit_id);
}
static void draw_button(HDC dc, int x, int y, int w, int h, const wchar_t *label,
                        COLORREF bg, COLORREF fg, COLORREF border, int hit_id) {
    RECT rc = {x, y, x + w, y + h};
    fill_round(dc, rc, 12, bg, border);
    HFONT f = font(15, 1);
    HGDIOBJ of = SelectObject(dc, f);
    SetTextColor(dc, fg);
    SetBkMode(dc, TRANSPARENT);
    DrawTextW(dc, label, -1, &rc,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX
              | (g_lang_ar ? DT_RTLREADING : 0));
    SelectObject(dc, of);
    DeleteObject(f);
    if (hit_id) add_hit(x, y, w, h, hit_id);
}
static void chip(HDC dc, const wchar_t *label, int right_x, int y,
                 COLORREF bg, COLORREF fg) {
    HFONT f = font(13, 1);
    HGDIOBJ of = SelectObject(dc, f);
    SIZE sz; GetTextExtentPoint32W(dc, label, (int)wcslen(label), &sz);
    int w = sz.cx + 24;
    int x = g_lang_ar ? right_x : right_x - w;
    RECT rc = {x, y, x + w, y + 26};
    fill_round(dc, rc, 26, bg, bg);
    SetTextColor(dc, fg);
    SetBkMode(dc, TRANSPARENT);
    DrawTextW(dc, label, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX
              | (g_lang_ar ? DT_RTLREADING : 0));
    SelectObject(dc, of);
    DeleteObject(f);
}

static const wchar_t *verdict_label(EgVerdict v) {
    switch (v) {
    case EG_VERDICT_ECHO_PATH: return L(L"مسار التكرار", L"Echo path");
    case EG_VERDICT_POSSIBLE_ECHO: return L(L"احتمال تكرار", L"Possible echo");
    case EG_VERDICT_VOICE_ROOM: return L(L"صوت الروم - ما نلمسه", L"Voice room - untouched");
    case EG_VERDICT_MEDIA: return L(L"قناة Media - ما نلمسها", L"Media channel - untouched");
    case EG_VERDICT_GAME: return L(L"صوت تطبيق - يوصل الشير", L"App audio - goes to share");
    case EG_VERDICT_AUX: return L(L"قناة Aux - ما نلمسها", L"Aux channel - untouched");
    case EG_VERDICT_MIC_INPUT: return L(L"مدخل مايك - ما نلمسه", L"Mic input - untouched");
    case EG_VERDICT_DISCORD_OTHER: return L(L"ديسكورد - ما نلمسه", L"Discord - untouched");
    case EG_VERDICT_SYSTEM: return L(L"أصوات النظام", L"System sounds");
    default: return L(L"صوت تطبيق - ما نلمسه", L"App audio - untouched");
    }
}
static const wchar_t *verdict_reason(const EgSession *s) {
    switch (eg_session_verdict(s)) {
    case EG_VERDICT_ECHO_PATH:
        return s->is_muted
            ? L(L"ذي الجلسة مكتومة، فصوتك ما يدخل الشير مرة ثانية.",
                L"This session is muted, so your voice does not enter the share again.")
            : L(L"ديسكورد يشغّل صوت مايكك هنا، والشير يلتقط صوت النظام فيتكرر صوتك. ذي وحدها اللي نكتمها.",
                L"Discord plays your mic feed here and the share captures system audio, duplicating your voice. Only this one gets muted.");
    case EG_VERDICT_POSSIBLE_ECHO:
        return L(L"قناة بث Sonar؛ قد تكون خلطة مقصودة، فما نكتمها إلا بموافقتك.",
                 L"Sonar Stream channel; may be an intended mix, muted only with your approval.");
    case EG_VERDICT_VOICE_ROOM:
        return L(L"ذي أصوات اللي معك بالروم. نتركها مثل ما هي دائمًا.",
                 L"Voices of people in your room. Always left as-is.");
    case EG_VERDICT_MEDIA:
        return L(L"قناة الميديا في Sonar (موسيقى/متصفح أو صوت بث تشاهده). ما نكتمها.",
                 L"Sonar Media channel (music/browser or a stream you watch). We never mute it.");
    case EG_VERDICT_GAME:
        return L(L"صوت اللعبة والتطبيق اللي فاتحه، وذا اللي يوصل الشير للمشاهدين.",
                 L"Game/app audio you opened - this is what viewers hear in the share.");
    case EG_VERDICT_MIC_INPUT:
        return L(L"مايكك يدخل من هنا لديسكورد. ما نلمسه أبدًا.",
                 L"Your mic enters Discord here. Never touched.");
    default:
        return L(L"جلسة صوت عادية، خارج مسار التكرار المعروف.",
                 L"Ordinary audio session, outside the known echo path.");
    }
}

static int echo_state(void) {
    /* 0 = no echo session, 1 = echo session active unmuted, 2 = muted */
    int found = 0;
    for (int i = 0; i < g_sess_count; i++) {
        if (eg_session_verdict(&g_sess[i]) == EG_VERDICT_ECHO_PATH) {
            if (!g_sess[i].is_muted) return 1;
            found = 2;
        }
    }
    return found;
}

#define SIDEBAR_W 200
#define PAD 24

static void draw_sidebar(HDC dc, int W, int H) {
    int sx = g_lang_ar ? W - SIDEBAR_W : 0;
    RECT rc = {sx, 0, sx + SIDEBAR_W, H};
    fill_rect_c(dc, rc, C_SIDEBAR);
    RECT line = g_lang_ar ? (RECT){sx, 0, sx + 1, H} : (RECT){sx + SIDEBAR_W - 1, 0, sx + SIDEBAR_W, H};
    fill_rect_c(dc, line, C_BORDER);
    /* logo mark */
    int lx = g_lang_ar ? sx + SIDEBAR_W - PAD - 36 : sx + PAD;
    RECT logo = {lx, 22, lx + 36, 58};
    fill_round(dc, logo, 10, C_GREEN, C_GREEN);
    /* waveform bars */
    int bars[4] = {8, 18, 12, 20};
    for (int i = 0; i < 4; i++) {
        int bx = lx + 7 + i * 6;
        RECT b = {bx, 40 - bars[i] / 2, bx + 3, 40 + bars[i] / 2};
        fill_rect_c(dc, b, C_ACCENT_TXT);
    }
    int tx = g_lang_ar ? sx + 16 : sx + PAD + 46;
    int tw = SIDEBAR_W - 16 - 46 - 12;
    text_ltr(dc, L"Marra", tx, 24, tw, 19, C_TEXT, 1);
    text(dc, L(L"صوت التطبيق بالشير، صوتك مرة وحدة", L"App audio in share, voice once"),
         g_lang_ar ? sx + 16 : sx + PAD, 66, SIDEBAR_W - 32, 12, C_FAINT, 0, 1);

    const wchar_t *nav[4] = {
        L(L"الرئيسية", L"Home"), L(L"التشخيص", L"Diagnostics"),
        L(L"الإعدادات", L"Settings"), L(L"حول", L"About")
    };
    for (int i = 0; i < 4; i++) {
        int y = 112 + i * 52;
        RECT item = {sx + 12, y, sx + SIDEBAR_W - 12, y + 44};
        if (g_page == i) {
            fill_round(dc, item, 12, C_CARD2, C_CARD2);
            RECT bar = g_lang_ar ? (RECT){sx + SIDEBAR_W - 15, y + 8, sx + SIDEBAR_W - 12, y + 36}
                                 : (RECT){sx + 12, y + 8, sx + 15, y + 36};
            fill_rect_c(dc, bar, C_GREEN);
        }
        text(dc, nav[i], sx + 24, y + 11, SIDEBAR_W - 48, 16,
             g_page == i ? C_TEXT : C_SUB, g_page == i, 0);
        add_hit(sx + 12, y, SIDEBAR_W - 24, 44, HIT_NAV0 + i);
    }
    /* bottom status pill */
    int py = H - 92;
    RECT pill = {sx + 12, py, sx + SIDEBAR_W - 12, py + 40};
    fill_round(dc, pill, 12, C_CARD, C_BORDER);
    dot(dc, g_lang_ar ? sx + SIDEBAR_W - 30 : sx + 30, py + 20, 5,
        g_protection ? C_GREEN : C_FAINT);
    text(dc, g_protection ? L(L"منع التكرار مفعّل", L"Echo guard on")
                          : L(L"منع التكرار مطفي", L"Echo guard off"),
         sx + 16, py + 11, SIDEBAR_W - 56, 13, C_SUB, 0, 0);
    text_ltr(dc, L"Marra 0.0.1", sx + 16, H - 40, SIDEBAR_W - 32, 12, C_FAINT, 0);
}

static int card(HDC dc, int x, int y, int w, int h) {
    RECT rc = {x, y, x + w, y + h};
    fill_round(dc, rc, 16, C_CARD, C_BORDER);
    return y;
}

/* session row; returns height */
static int session_row(HDC dc, const EgSession *s, const wchar_t *epname, int x, int y, int w) {
    EgVerdict v = eg_session_verdict(s);
    int h = 78;
    RECT rc = {x, y, x + w, y + h};
    COLORREF bg = v == EG_VERDICT_ECHO_PATH ? C_RED_BG : C_CARD2;
    COLORREF bd = v == EG_VERDICT_ECHO_PATH ? RGB(120, 52, 52) : C_BORDER;
    fill_round(dc, rc, 12, bg, bd);
    dot(dc, g_lang_ar ? x + w - 20 : x + 20, y + 22, 5,
        s->state == 1 ? C_GREEN : C_FAINT);
    wchar_t title[512];
    wchar_t proc[128];
    utf8_to_wide(s->process_name[0] ? s->process_name : "?", proc, 128);
    _snwprintf_s(title, 512, _TRUNCATE, L"%s · %s", proc, epname);
    int tx = x + 16, tw = w - 32;
    text_ltr(dc, title, tx, y + 10, tw - 190, 15, C_TEXT, 1);
    chip(dc, verdict_label(v), g_lang_ar ? x + 16 : x + w - 16, y + 8,
         v == EG_VERDICT_ECHO_PATH ? RGB(90, 32, 32) : C_GREEN_BG,
         v == EG_VERDICT_ECHO_PATH ? C_RED : C_GREEN);
    wchar_t meta[256];
    _snwprintf_s(meta, 256, _TRUNCATE, L"%s · PID %lu · %s %d%% · %s",
                 s->state == 1 ? L(L"نشطة الآن", L"active") : L(L"غير نشطة", L"inactive"),
                 s->pid, L(L"الصوت", L"volume"), (int)(s->volume * 100 + 0.5f),
                 s->is_muted ? L(L"مكتومة", L"muted") : L(L"غير مكتومة", L"not muted"));
    text(dc, meta, tx, y + 34, tw, 12, C_FAINT, 0, 0);
    text(dc, verdict_reason(s), tx, y + 52, tw, 13, C_SUB, 0, 0);
    return h;
}

static int paint_home(HDC dc, int x0, int W) {
    int x = x0 + PAD, w = W - PAD * 2;
    int y = 24 - g_scroll[0];
    y += text(dc, L(L"الشير يسمع التطبيق، مو صوتك مرتين",
                    L"The share hears the app, not your voice twice"),
              x, y, w, 26, C_TEXT, 1, 1) + 4;
    y += text(dc, L(L"افتح الشير وتكلم عادي. مرة يراقب مسارات الصوت ويوقف المسار اللي يرجّع صوتك داخل البث.",
                    L"Share your screen and talk normally. EchoGuard watches audio paths and stops the one feeding your voice back into the stream."),
              x, y, w, 14, C_SUB, 0, 1) + 16;

    /* hero flow card */
    int hero_h = 176;
    card(dc, x, y, w, hero_h);
    text(dc, L(L"وش يوصل وين؟", L"What goes where?"), x + 18, y + 14, w - 36, 17, C_TEXT, 1, 0);
    int row_w = (w - 36 - 44) / 2;
    int rx1 = g_lang_ar ? x + 18 + row_w + 44 : x + 18;
    int rx2 = g_lang_ar ? x + 18 : x + 18 + row_w + 44;
    const wchar_t *src[2] = { L(L"صوت اللعبة / التطبيق", L"Game / app audio"),
                              L(L"صوتك", L"Your voice") };
    const wchar_t *src_sub[2] = { L(L"اللي فاتحه على شاشتك", L"what you have open"),
                                  L(L"من المايك، كالعادة", L"from your mic, as usual") };
    const wchar_t *dst[2] = { L(L"الشير", L"Share"), L(L"الروم الصوتي - مرة وحدة", L"Voice room - once") };
    const wchar_t *dst_sub[2] = { L(L"يسمعونه المشاهدون", L"viewers hear it"),
                                  L(L"وما يدخل الشير مرة ثانية", L"and not into the share again") };
    for (int i = 0; i < 2; i++) {
        int ry = y + 48 + i * 52;
        RECT a = {rx1, ry, rx1 + row_w, ry + 44};
        RECT b = {rx2, ry, rx2 + row_w, ry + 44};
        fill_round(dc, a, 10, C_CARD2, C_BORDER);
        fill_round(dc, b, 10, i == 0 ? C_GREEN_BG : C_CARD2, i == 0 ? C_GREEN : C_BORDER);
        text(dc, src[i], rx1 + 14, ry + 6, row_w - 28, 15, C_TEXT, 1, 0);
        text(dc, src_sub[i], rx1 + 14, ry + 25, row_w - 28, 12, C_FAINT, 0, 0);
        text(dc, dst[i], rx2 + 14, ry + 6, row_w - 28, 15, C_TEXT, 1, 0);
        text(dc, dst_sub[i], rx2 + 14, ry + 25, row_w - 28, 12, C_FAINT, 0, 0);
        /* arrow */
        int ax = g_lang_ar ? rx2 + row_w + 8 : rx1 + row_w + 8;
        HPEN pen = CreatePen(PS_SOLID, 3, C_GREEN);
        HGDIOBJ op = SelectObject(dc, pen);
        int ay = ry + 22, dir = g_lang_ar ? -1 : 1;
        int tip = dir < 0 ? ax + 2 : ax + 26;
        MoveToEx(dc, ax + 2, ay, NULL); LineTo(dc, ax + 27, ay);
        MoveToEx(dc, tip, ay, NULL); LineTo(dc, tip - dir * 9, ay - 7);
        MoveToEx(dc, tip, ay, NULL); LineTo(dc, tip - dir * 9, ay + 7);
        SelectObject(dc, op); DeleteObject(pen);
    }
    int es = echo_state();
    RECT banner = {x + 18, y + hero_h - 0, x + w - 18, y + hero_h};
    (void)banner;
    y += hero_h + 10;
    /* status banner */
    const wchar_t *bmsg;
    COLORREF bbg, bfg;
    if (es == 1) {
        bmsg = L(L"مسار التكرار شغال الآن: صوتك يدخل الشير مرة ثانية. فعّل منع التكرار تحت.",
                 L"Echo path is live: your voice enters the share a second time. Turn on echo guard below.");
        bbg = C_RED_BG; bfg = C_RED;
    } else if (es == 2) {
        bmsg = L(L"مسار التكرار موقوف. صوت التطبيق يوصل الشير، وصوتك من الروم مرة وحدة.",
                 L"Echo path stopped. App audio reaches the share; your voice comes from the room once.");
        bbg = C_GREEN_BG; bfg = C_GREEN;
    } else {
        bmsg = L(L"ما لقينا مسار تكرار معروف الآن. إذا فيه صدى، شوف بطاقة مشاهدة بثك تحت والجلسات الحية.",
                 L"No known echo path found right now. If you hear echo, check the self-watch card and live sessions below.");
        bbg = C_CARD2; bfg = C_SUB;
    }
    RECT brc = {x, y, x + w, y + 40};
    fill_round(dc, brc, 12, bbg, bbg);
    text(dc, bmsg, x + 16, y + 11, w - 32, 14, bfg, 1, 0);
    y += 52;

    /* self-watch warning */
    if (eg_selfwatch_channel_count(g_sess, g_sess_count) >= 2) {
        int wh = 92;
        RECT wrc = {x, y, x + w, y + wh};
        fill_round(dc, wrc, 16, C_AMBER_BG, RGB(110, 84, 32));
        text(dc, L(L"تشاهد بثك بنفس الجهاز؟", L"Watching your own stream on this PC?"),
             x + 18, y + 12, w - 36, 17, C_AMBER, 1, 0);
        text(dc, L(L"ذا غالبًا سبب الصدى: صوت البث عندك يرجع للشير ويتكرر. اضغط Stop Watching في ديسكورد، أو اكتم صوت البث عندك (Mute) وخلّ Stream Volume صفر. المشاهدون ما يتأثرون.",
                   L"This is the likely echo cause: your stream audio plays locally, re-enters the share, and repeats. Click Stop Watching in Discord, or mute the stream for yourself. Viewers are unaffected."),
             x + 18, y + 38, w - 36, 14, C_TEXT, 0, 1);
        y += wh + 14;
    }

    /* protection card */
    int prot_h = g_protection ? 300 : 196;
    card(dc, x, y, w, prot_h);
    text(dc, L(L"منع التكرار", L"Echo guard"), x + 18, y + 14, w - 110, 19, C_TEXT, 1, 0);
    draw_toggle(dc, g_lang_ar ? x + 18 : x + w - 70, y + 14, g_protection, HIT_TOGGLE_PROT);
    text(dc, g_protection
             ? L(L"مفعّلة - مسار التكرار المعروف نوقفه فورًا، والحالات غير المؤكدة ما نلمسها.",
                 L"On - the known echo path is stopped immediately; uncertain cases stay untouched.")
             : L(L"مطفية - صوتك قد يوصل الشير مرة ثانية مع صوت التطبيق.",
                 L"Off - your voice may enter the share a second time with app audio."),
         x + 18, y + 44, w - 36, 14, C_SUB, 0, 1);
    /* mode segmented */
    const wchar_t *modes[3] = { L(L"تشخيص فقط", L"Diagnose only"),
                                L(L"إصلاح بموافقتي", L"Assisted fix"),
                                L(L"إصلاح آمن تلقائي", L"Safe auto fix") };
    int seg_w = (w - 36 - 8) / 3;
    for (int i = 0; i < 3; i++) {
        int idx = g_lang_ar ? 2 - i : i;
        int sx2 = x + 18 + i * (seg_w + 4);
        RECT src = {sx2, y + 76, sx2 + seg_w, y + 112};
        int sel = (int)g_mode == idx;
        fill_round(dc, src, 10, sel ? C_GREEN_BG : C_CARD2, sel ? C_GREEN : C_BORDER);
        HFONT f = font(14, sel);
        HGDIOBJ of = SelectObject(dc, f);
        SetTextColor(dc, sel ? C_TEXT : C_SUB); SetBkMode(dc, TRANSPARENT);
        DrawTextW(dc, modes[idx], -1, &src, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX
                  | (g_lang_ar ? DT_RTLREADING : 0));
        SelectObject(dc, of); DeleteObject(f);
        add_hit(sx2, y + 76, seg_w, 36, HIT_MODE0 + idx);
    }
    text(dc, g_mode == EG_MODE_DIAGNOSE
             ? L(L"نشخّص ونعرض بس، ما نغيّر أي شيء.", L"We only diagnose and show; nothing changes.")
             : g_mode == EG_MODE_ASSISTED
             ? L(L"نعرض الإصلاح وننتظر موافقتك قبل أي كتم.", L"We show the fix and wait for your approval before muting.")
             : L(L"إذا ظهر مسار التكرار المعروف نوقفه فورًا. غير المؤكد ما نلمسه.",
                 L"The known echo path is stopped immediately. Uncertain cases stay untouched."),
         x + 18, y + 120, w - 36, 13, C_FAINT, 0, 1);
    int py = y + 146;
    if (g_protection) {
        RECT grc = {x + 18, py, x + w - 18, py + 84};
        fill_round(dc, grc, 12, C_GREEN_BG, C_GREEN_BG);
        const wchar_t *lines[3] = {
            L(L"صوتك انشال من البث فقط - ما عاد يدخل الشير مرة ثانية.",
              L"Your voice was removed from the stream only."),
            L(L"صوتك بالروم الصوتي باقي مثل ما هو - اللي معك يسمعونك عادي مرة وحدة.",
              L"Your voice in the room stays as-is - heard once."),
            L(L"صوت اللعبة والتطبيق بالبث باقي - المشاهدون يسمعون وش فاتح.",
              L"Game/app audio in the stream stays - viewers hear what you opened.")
        };
        for (int i = 0; i < 3; i++) {
            dot(dc, g_lang_ar ? x + w - 34 : x + 34, py + 20 + i * 26, 4, C_GREEN);
            text(dc, lines[i], x + 34, py + 11 + i * 26, w - 84, 14, C_TEXT, 0, 0);
        }
        py += 96;
    }
    draw_button(dc, x + 18, py, w - 36, 42,
                L(L"أوقف الحماية ورجّع كل شيء مثل ما كان", L"Stop protection and restore everything"),
                C_RED_BG, C_RED, RGB(110, 52, 52), HIT_RESTORE);
    y += prot_h + 14;

    /* live sessions */
    int sess_h = 76 + (g_sess_count ? g_sess_count * 86 : 40);
    card(dc, x, y, w, sess_h);
    text(dc, L(L"الجلسات الحية الآن", L"Live sessions"), x + 18, y + 14, w - 200, 17, C_TEXT, 1, 0);
    draw_button(dc, g_lang_ar ? x + 18 : x + w - 128, y + 12, 110, 34,
                L(L"فحص الآن", L"Scan now"), C_CARD2, C_TEXT, C_BORDER, HIT_RESCAN);
    text(dc, L(L"كل جلسة صوت يراها ويندوز، وحكمنا عليها وليش. مسار التكرار يظهر أولًا بالأحمر.",
               L"Every audio session Windows sees, our verdict and why. The echo path shows first in red."),
         x + 18, y + 42, w - 36, 13, C_SUB, 0, 1);
    int sy = y + 70;
    if (!g_sess_count) {
        text(dc, L(L"ما لقينا جلسات صوت نشطة. شغّل ديسكورد وادخل روم وافتح الشير ثم افحص.",
                   L"No audio sessions found. Open Discord, join a room, start sharing, then scan."),
             x + 18, sy, w - 36, 14, C_SUB, 0, 1);
    }
    /* echo path first, then rest in scan order */
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < g_sess_count; i++) {
            int is_echo = eg_session_verdict(&g_sess[i]) == EG_VERDICT_ECHO_PATH;
            if ((pass == 0) != is_echo) continue;
            sy += session_row(dc, &g_sess[i], g_sess_epname[i], x + 18, sy, w - 36) + 8;
        }
    }
    y += sess_h + 14;

    /* guidance */
    int gh = 148;
    card(dc, x, y, w, gh);
    text(dc, L(L"عشان يسمعون وش فاتح", L"So viewers hear what you opened"),
         x + 18, y + 14, w - 36, 17, C_TEXT, 1, 0);
    const wchar_t *steps[3] = {
        L(L"١. شارك الشاشة كاملة في ديسكورد وفعّل الصوت (Sound) قبل ما تبدأ.",
          L"1. Share your entire screen in Discord with Sound ON."),
        L(L"٢. مع Sonar: مخرج ويندوز الافتراضي على Sonar - Game، ومخرج ديسكورد على Sonar - Chat، ومدخل ديسكورد على Sonar - Microphone.",
          L"2. With Sonar: Windows default output = Sonar - Game, Discord output = Sonar - Chat, Discord input = Sonar - Microphone."),
        L(L"٣. لا تشاهد بثك بنفس الجهاز بصوت مفتوح؛ ذا يرجّع الصوت للشير ويصنع صدى.",
          L"3. Don't watch your own stream with sound on this PC; it feeds back into the share.")
    };
    for (int i = 0; i < 3; i++)
        text(dc, steps[i], x + 18, y + 44 + i * 32, w - 36, 14, C_SUB, 0, 1);
    y += gh + 24;
    return y + g_scroll[0];
}

static const wchar_t *channel_label(const Endpoint *ep) {
    if (ep->vkind == EG_VK_SONAR) {
        switch (ep->channel) {
        case EG_CH_GAME: return L(L"Sonar · Game - صوت اللعبة والتطبيق", L"Sonar · Game - app audio");
        case EG_CH_CHAT: return L(L"Sonar · Chat - الروم الصوتي", L"Sonar · Chat - voice room");
        case EG_CH_MEDIA: return L(L"Sonar · Media - قناة الميديا", L"Sonar · Media channel");
        case EG_CH_AUX: return L(L"Sonar · Aux", L"Sonar · Aux");
        case EG_CH_MICROPHONE: return L(L"Sonar · Microphone - المايك", L"Sonar · Microphone");
        case EG_CH_STREAM: return L(L"Sonar · Stream - خلطة البث", L"Sonar · Stream mix");
        default: return L"Sonar";
        }
    }
    switch (ep->vkind) {
    case EG_VK_VOICEMEETER: return L"Voicemeeter";
    case EG_VK_WAVELINK: return L"Wave Link";
    case EG_VK_CABLE: return L(L"كيبل افتراضي", L"Virtual cable");
    case EG_VK_OTHER_VIRTUAL: return L(L"جهاز افتراضي", L"Virtual device");
    default: return L(L"جهاز فعلي", L"Physical device");
    }
}

static int paint_diag(HDC dc, int x0, int W) {
    int x = x0 + PAD, w = W - PAD * 2;
    int y = 24 - g_scroll[1];
    y += text(dc, L(L"التشخيص", L"Diagnostics"), x, y, w, 26, C_TEXT, 1, 0) + 4;
    y += text(dc, L(L"أجهزة الصوت والجلسات مثل ما يراها ويندوز الآن. ما نغيّر شيء من ذي الصفحة.",
                    L"Audio devices and sessions as Windows sees them now. Nothing changes from this page."),
              x, y, w, 14, C_SUB, 0, 1) + 16;
    for (int flow = 0; flow < 2; flow++) {
        int n = 0;
        for (int i = 0; i < g_ep_count; i++) if ((int)g_eps[i].flow == flow) n++;
        int h = 64 + (n ? n * 58 : 36);
        card(dc, x, y, w, h);
        text(dc, flow == 0 ? L(L"أجهزة الإخراج", L"Output devices")
                           : L(L"أجهزة الإدخال (المايكات)", L"Input devices (mics)"),
             x + 18, y + 14, w - 36, 17, C_TEXT, 1, 0);
        int ry = y + 46;
        if (!n) text(dc, L(L"لا أجهزة نشطة.", L"No active devices."), x + 18, ry, w - 36, 14, C_SUB, 0, 0);
        for (int i = 0; i < g_ep_count; i++) {
            Endpoint *ep = &g_eps[i];
            if ((int)ep->flow != flow) continue;
            RECT rc = {x + 18, ry, x + w - 18, ry + 50};
            fill_round(dc, rc, 10, C_CARD2, C_BORDER);
            text_ltr(dc, ep->name, g_lang_ar ? x + 170 : x + 32, ry + 7, w - 220, 14, C_TEXT, 1);
            text(dc, channel_label(ep), x + 32, ry + 28, w - 260, 12, C_FAINT, 0, 0);
            if (ep->def_console)
                chip(dc, L(L"الافتراضي", L"Default"), g_lang_ar ? x + 32 : x + w - 32, ry + 12, C_GREEN_BG, C_GREEN);
            else if (ep->def_comm)
                chip(dc, L(L"افتراضي المحادثة", L"Default comms"), g_lang_ar ? x + 32 : x + w - 32, ry + 12, C_CARD, C_SUB);
            ry += 58;
        }
        y += h + 14;
    }
    int h = 70 + (g_sess_count ? g_sess_count * 86 : 40);
    card(dc, x, y, w, h);
    text(dc, L(L"كل الجلسات وحكمها", L"All sessions and verdicts"), x + 18, y + 14, w - 36, 17, C_TEXT, 1, 0);
    int sy = y + 48;
    if (!g_sess_count)
        text(dc, L(L"لا جلسات.", L"No sessions."), x + 18, sy, w - 36, 14, C_SUB, 0, 0);
    for (int i = 0; i < g_sess_count; i++)
        sy += session_row(dc, &g_sess[i], g_sess_epname[i], x + 18, sy, w - 36) + 8;
    y += h + 24;
    return y + g_scroll[1];
}

static int setting_row(HDC dc, int x, int y, int w, const wchar_t *title,
                       const wchar_t *sub, int on, int hit_id) {
    RECT rc = {x, y, x + w, y + 68};
    fill_round(dc, rc, 12, C_CARD, C_BORDER);
    text(dc, title, x + 18, y + 10, w - 110, 16, C_TEXT, 1, 0);
    text(dc, sub, x + 18, y + 34, w - 110, 13, C_SUB, 0, 1);
    draw_toggle(dc, g_lang_ar ? x + 18 : x + w - 70, y + 20, on, hit_id);
    return 76;
}

static int paint_settings(HDC dc, int x0, int W) {
    int x = x0 + PAD, w = W - PAD * 2;
    int y = 24 - g_scroll[2];
    y += text(dc, L(L"الإعدادات", L"Settings"), x, y, w, 26, C_TEXT, 1, 0) + 18;
    y += setting_row(dc, x, y, w, L(L"منع التكرار", L"Echo guard"),
        L(L"يوقف مسار التكرار المعروف حسب الوضع المختار في الرئيسية.",
          L"Stops the known echo path per the mode chosen on Home."),
        g_protection, HIT_SET_PROT);
    y += setting_row(dc, x, y, w, L(L"التشغيل مع ويندوز", L"Start with Windows"),
        L(L"يفتح بالخلفية في شريط النظام عند تسجيل الدخول.",
          L"Starts in the system tray at sign-in."),
        g_startup, HIT_SET_STARTUP);
    y += setting_row(dc, x, y, w, L(L"الإغلاق يخفي لشريط النظام", L"Close hides to tray"),
        L(L"زر الإغلاق يخفي النافذة والحماية تبقى شغالة. الخروج الكامل من قائمة الشريط.",
          L"Close hides the window, protection keeps running. Full exit is in the tray menu."),
        g_close_tray, HIT_SET_TRAY);
    /* language */
    RECT rc = {x, y, x + w, y + 68};
    fill_round(dc, rc, 12, C_CARD, C_BORDER);
    text(dc, L(L"اللغة", L"Language"), x + 18, y + 10, w - 200, 16, C_TEXT, 1, 0);
    text(dc, g_lang_ar ? L"العربية" : L"English", x + 18, y + 34, w - 200, 13, C_SUB, 0, 0);
    draw_button(dc, g_lang_ar ? x + 18 : x + w - 138, y + 16, 120, 36,
                g_lang_ar ? L"English" : L"العربية", C_CARD2, C_TEXT, C_BORDER, HIT_SET_LANG);
    y += 76;
    RECT rc2 = {x, y, x + w, y + 68};
    fill_round(dc, rc2, 12, C_CARD, C_BORDER);
    text(dc, L(L"ملفات مرة", L"Marra files"), x + 18, y + 10, w - 220, 16, C_TEXT, 1, 0);
    text(dc, L(L"الإعدادات وسجل التغييرات والسجل التقني المحدود. لا تسجيل صوت ولا بيانات ترسل لأي مكان.",
               L"Settings, change journal and bounded technical log. No audio recording, nothing sent anywhere."),
         x + 18, y + 34, w - 220, 13, C_SUB, 0, 1);
    draw_button(dc, g_lang_ar ? x + 18 : x + w - 158, y + 16, 140, 36,
                L(L"افتح المجلد", L"Open folder"), C_CARD2, C_TEXT, C_BORDER, HIT_OPEN_FOLDER);
    y += 92;
    return y + g_scroll[2];
}

static int paint_about(HDC dc, int x0, int W) {
    int x = x0 + PAD, w = W - PAD * 2;
    int y = 24 - g_scroll[3];
    y += text(dc, L(L"حول مرة", L"About Marra"), x, y, w, 26, C_TEXT, 1, 0) + 18;
    int h = 430;
    card(dc, x, y, w, h);
    struct { const wchar_t *k, *v; } rows[] = {
        { L(L"الإصدار", L"Version"), L"0.0.1" },
        { L(L"المحرك", L"Engine"), L(L"Windows Core Audio (MMDevice + جلسات الصوت) - واجهات موثقة فقط",
                                     L"Windows Core Audio (MMDevice + audio sessions), documented APIs only") },
        { L(L"البناء", L"Build"), L(L"برنامج أصلي C/Win32 ملف واحد خفيف، بلا مكتبات خارجية وبلا تثبيت",
                                    L"Native C/Win32 single lightweight exe, no third-party libraries, no install") },
        { L(L"الخصوصية", L"Privacy"), L(L"لا يسجل صوتًا، لا يتصل بالنت، لا صلاحيات مدير، لا حقن ولا تعريفات",
                                        L"No recording, no network, no admin, no injection or drivers") },
        { L(L"الألعاب", L"Games"), L(L"لا يلمس الألعاب أو ذاكرتها أو أنظمة الحماية؛ تطبيق مستخدم عادي",
                                    L"Never touches games, their memory, or anti-cheat; a plain user-mode app") },
        { L(L"الحدود", L"Limits"), L(L"الإصلاح التلقائي لمسار Sonar المعروف فقط؛ باقي الحالات تشخيص وإرشاد بموافقتك",
                                     L"Auto-fix covers the known Sonar path only; other cases are diagnosis and guidance") },
        { L(L"الاسم", L"Name"), L(L"مرة (Marra): صوتك مرة وحدة. كان اسمه EchoGuard وغيّرناه لأن الاسم مستخدم من مشروع آخر بنفس المجال. بُني بمساعدة ذكاء اصطناعي.",
                                   L"Marra: your voice once. Renamed from EchoGuard because that name is used by another project in this space. Built with AI assistance.") },
    };
    int ry = y + 18;
    for (int i = 0; i < 7; i++) {
        text(dc, rows[i].k, x + 18, ry, 150, 14, C_FAINT, 1, 0);
        int vh = text(dc, rows[i].v, g_lang_ar ? x + 18 : x + 180, ry,
                      g_lang_ar ? w - 190 : w - 216, 14, C_TEXT, 0, 1);
        ry += (vh > 22 ? vh : 22) + 16;
    }
    y += h + 24;
    return y + g_scroll[3];
}

static void paint(HWND hwnd) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(hwnd, &ps);
    RECT cr; GetClientRect(hwnd, &cr);
    int W = cr.right, H = cr.bottom;
    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bmp = CreateCompatibleBitmap(dc, W, H);
    HGDIOBJ ob = SelectObject(mem, bmp);
    fill_rect_c(mem, cr, C_BG);
    g_hit_count = 0;
    int content_w = W - SIDEBAR_W;
    int x0 = g_lang_ar ? 0 : SIDEBAR_W;
    /* clip content */
    HRGN clip = CreateRectRgn(x0, 0, x0 + content_w, H);
    SelectClipRgn(mem, clip);
    int total = 0;
    switch (g_page) {
    case 0: total = paint_home(mem, x0, content_w); break;
    case 1: total = paint_diag(mem, x0, content_w); break;
    case 2: total = paint_settings(mem, x0, content_w); break;
    default: total = paint_about(mem, x0, content_w); break;
    }
    g_content_h[g_page] = total;
    SelectClipRgn(mem, NULL);
    DeleteObject(clip);
    draw_sidebar(mem, W, H);
    BitBlt(dc, 0, 0, W, H, mem, 0, 0, SRCCOPY);
    SelectObject(mem, ob);
    DeleteObject(bmp);
    DeleteDC(mem);
    EndPaint(hwnd, &ps);
}

/* ---------- tray ---------- */
static HICON make_icon(void) {
    HDC dc = GetDC(NULL);
    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bmp = CreateCompatibleBitmap(dc, 32, 32);
    HBITMAP mask = CreateBitmap(32, 32, 1, 1, NULL);
    HGDIOBJ ob = SelectObject(mem, bmp);
    RECT rc = {0, 0, 32, 32};
    fill_round(mem, rc, 8, C_GREEN, C_GREEN);
    int bars[4] = {8, 18, 12, 20};
    for (int i = 0; i < 4; i++) {
        RECT b = {6 + i * 6, 16 - bars[i] / 2, 9 + i * 6, 16 + bars[i] / 2};
        fill_rect_c(mem, b, C_ACCENT_TXT);
    }
    SelectObject(mem, ob);
    ICONINFO ii = {TRUE, 0, 0, mask, bmp};
    HICON icon = CreateIconIndirect(&ii);
    DeleteObject(bmp); DeleteObject(mask);
    DeleteDC(mem); ReleaseDC(NULL, dc);
    return icon;
}
static void tray_update(void) {
    if (!g_tray_added) return;
    _snwprintf_s(g_nid.szTip, 128, _TRUNCATE, L"Marra - %s",
                 g_protection ? L(L"منع التكرار مفعّل", L"echo guard on")
                              : L(L"منع التكرار مطفي", L"echo guard off"));
    Shell_NotifyIconW(NIM_MODIFY, &g_nid);
}
static void tray_add(HWND hwnd) {
    memset(&g_nid, 0, sizeof g_nid);
    g_nid.cbSize = sizeof g_nid;
    g_nid.hWnd = hwnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAY;
    g_nid.hIcon = LoadIconW(g_inst, MAKEINTRESOURCEW(101));
    if (!g_nid.hIcon) g_nid.hIcon = make_icon();
    wcscpy_s(g_nid.szTip, 128, L"Marra");
    g_tray_added = Shell_NotifyIconW(NIM_ADD, &g_nid);
}

/* ---------- actions ---------- */
static void refresh(int apply) {
    scan_all();
    if (apply) {
        apply_protection();
        scan_all(); /* reflect muted state */
    }
    tray_update();
    if (g_hwnd) InvalidateRect(g_hwnd, NULL, FALSE);
}
static void set_protection(int on) {
    g_protection = on;
    if (g_hwnd) SetTimer(g_hwnd, TIMER_SCAN, on ? 3000 : 10000, NULL);
    settings_save();
    if (on) {
        g_asked_key[0] = 0;
        refresh(1);
        log_line("protection on");
    } else {
        restore_owned();
        refresh(0);
        log_line("protection off, restored");
    }
}
static void handle_hit(int id) {
    switch (id) {
    case HIT_NAV0: case HIT_NAV1: case HIT_NAV2: case HIT_NAV3:
        g_page = id - HIT_NAV0; break;
    case HIT_TOGGLE_PROT: case HIT_SET_PROT:
        set_protection(!g_protection); return;
    case HIT_MODE0: case HIT_MODE1: case HIT_MODE2:
        g_mode = (EgMode)(id - HIT_MODE0);
        settings_save();
        if (g_protection) { g_asked_key[0] = 0; refresh(1); return; }
        break;
    case HIT_RESTORE:
        set_protection(0);
        wcscpy_s(g_status, 256, L(L"رجع كل شيء مثل ما كان.", L"Everything restored."));
        return;
    case HIT_RESCAN:
        refresh(g_protection); return;
    case HIT_SET_STARTUP:
        startup_set(!g_startup); break;
    case HIT_SET_TRAY:
        g_close_tray = !g_close_tray; settings_save(); break;
    case HIT_SET_LANG:
        g_lang_ar = !g_lang_ar; settings_save(); tray_update(); break;
    case HIT_OPEN_FOLDER: {
        wchar_t dir[MAX_PATH]; app_dir(dir, MAX_PATH);
        ShellExecuteW(g_hwnd, L"open", dir, NULL, NULL, SW_SHOWNORMAL);
        break;
    }
    }
    InvalidateRect(g_hwnd, NULL, FALSE);
}

static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE:
        g_hwnd = hwnd;
        tray_add(hwnd);
        SetTimer(hwnd, TIMER_SCAN, g_protection ? 3000 : 10000, NULL);
        return 0;
    case WM_PAINT:
        paint(hwnd);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_SIZE:
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_TIMER:
        if (wp == TIMER_SCAN) refresh(g_protection);
        return 0;
    case WM_LBUTTONDOWN: {
        POINT pt = {LOWORD(lp), HIWORD(lp)};
        for (int i = g_hit_count - 1; i >= 0; i--) {
            if (PtInRect(&g_hits[i].rc, pt)) { handle_hit(g_hits[i].id); break; }
        }
        return 0;
    }
    case WM_MOUSEWHEEL: {
        RECT cr; GetClientRect(hwnd, &cr);
        int delta = GET_WHEEL_DELTA_WPARAM(wp);
        int max_scroll = g_content_h[g_page] - cr.bottom;
        if (max_scroll < 0) max_scroll = 0;
        g_scroll[g_page] -= delta / 2;
        if (g_scroll[g_page] < 0) g_scroll[g_page] = 0;
        if (g_scroll[g_page] > max_scroll) g_scroll[g_page] = max_scroll;
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }
    case WM_TRAY:
        if (lp == WM_LBUTTONDBLCLK) {
            ShowWindow(hwnd, SW_SHOW);
            SetForegroundWindow(hwnd);
        } else if (lp == WM_RBUTTONUP) {
            HMENU menu = CreatePopupMenu();
            AppendMenuW(menu, MF_STRING, 1, L(L"فتح مرة", L"Open Marra"));
            AppendMenuW(menu, MF_STRING, 2,
                        g_protection ? L(L"أوقف منع التكرار ورجّع كل شيء", L"Stop guard and restore")
                                     : L(L"فعّل منع التكرار", L"Enable echo guard"));
            AppendMenuW(menu, MF_STRING, 4, L(L"استعادة كل شيء", L"Restore everything"));
            AppendMenuW(menu, MF_STRING, 5, L(L"الإعدادات", L"Settings"));
            AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
            AppendMenuW(menu, MF_STRING, 3, L(L"خروج كامل", L"Exit completely"));
            POINT pt; GetCursorPos(&pt);
            SetForegroundWindow(hwnd);
            int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, NULL);
            DestroyMenu(menu);
            if (cmd == 1) { ShowWindow(hwnd, SW_SHOW); SetForegroundWindow(hwnd); }
            else if (cmd == 2) set_protection(!g_protection);
            else if (cmd == 3) DestroyWindow(hwnd);
            else if (cmd == 4) set_protection(0);
            else if (cmd == 5) { g_page = 2; ShowWindow(hwnd, SW_SHOW); SetForegroundWindow(hwnd); InvalidateRect(hwnd, NULL, FALSE); }
        }
        return 0;
    case WM_CLOSE:
        if (g_close_tray) {
            ShowWindow(hwnd, SW_HIDE);
            return 0;
        }
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd, TIMER_SCAN);
        restore_owned();
        if (g_tray_added) Shell_NotifyIconW(NIM_DELETE, &g_nid);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, LPWSTR cmdline, int show) {
    (void)prev; (void)show;
    g_inst = inst;
    /* single instance */
    HANDLE mutex = CreateMutexW(NULL, TRUE, L"EchoGuardNativeSingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND other = FindWindowW(L"MarraNativeWnd", NULL);
        if (other) { ShowWindow(other, SW_SHOW); SetForegroundWindow(other); }
        return 0;
    }
    int background = 0;
    if (cmdline) {
        if (wcsstr(cmdline, L"--background")) background = 1;
        if (wcsstr(cmdline, L"--demo-data")) g_demo = 1;
        if (wcsstr(cmdline, L"--page=diag")) g_page = 1;
        if (wcsstr(cmdline, L"--page=settings")) g_page = 2;
        if (wcsstr(cmdline, L"--page=about")) g_page = 3;
        if (wcsstr(cmdline, L"--lang=en")) g_lang_ar = 0;
    }
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    settings_load();
    if (cmdline && wcsstr(cmdline, L"--lang=en")) g_lang_ar = 0;
    if (g_demo) { g_protection = 1; g_mode = EG_MODE_AUTO; }
    /* stale journal from a crash: restore before anything else */
    if (!g_demo && journal_count() > 0) {
        log_line("stale journal found, restoring");
        restore_owned();
    }
    WNDCLASSW wc = {0};
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(101));
    if (!wc.hIcon) wc.hIcon = make_icon();
    wc.lpszClassName = L"MarraNativeWnd";
    RegisterClassW(&wc);
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"Marra",
                                WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                                980, 640, NULL, NULL, inst, NULL);
    if (!hwnd) return 1;
    g_hwnd = hwnd;
    refresh(g_protection);
    ShowWindow(hwnd, background ? SW_HIDE : SW_SHOW);
    if (!g_seen_intro && !g_demo && !background) {
        g_seen_intro = 1; settings_save();
        MessageBoxW(hwnd,
            L(L"أهلًا بك في مرة.\n\nالمشكلة: إذا شاركت شاشتك في ديسكورد، قد يسمع المشاهدون صوتك مرتين: مرة من الروم ومرة داخل البث.\n\nالحل: فعّل «منع التكرار» في الرئيسية، وشارك الشاشة كاملة مع الصوت. المشاهدون يسمعون وش فاتح، وصوتك يوصلهم مرة وحدة من الروم.\n\nوإذا شاهدت بثك بنفس الجهاز، اكتم صوت البث عندك أو اضغط Stop Watching، لأن ذا يصنع صدى.\n\nمرة ما يسجل صوتك ولا يتصل بالنت.",
              L"Welcome to Marra.\n\nThe problem: when you share your screen in Discord, viewers may hear your voice twice: once from the room and once inside the stream.\n\nThe fix: turn on Echo guard on Home, share your entire screen with sound. Viewers hear what you opened; your voice reaches them once from the room.\n\nIf you watch your own stream on this PC, mute it for yourself or click Stop Watching - that creates echo.\n\nMarra never records your voice and never connects to the internet."),
            L"Marra", MB_OK | MB_ICONINFORMATION);
    }
    UpdateWindow(hwnd);
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    CoUninitialize();
    CloseHandle(mutex);
    return (int)msg.wParam;
}
