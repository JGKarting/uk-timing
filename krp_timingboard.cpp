// KRP Timing Board - in-game TV-style timing tower for Kart Racing Pro.
// Plugin interface: GetModDataVersion 6 / GetInterfaceVersion 9 (Piboso krp_example.c).
// Build 64-bit, rename the output to .dlo, drop into the KRP plugins folder.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <cctype>
#include <cstdlib>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>
#include <algorithm>

#define EXPORT extern "C" __declspec(dllexport)

// ---- Settings: all can be changed in krp_timingboard.ini (next to the .dlo) ----
// Font file must exist in the plugins folder. Copy a .fnt font (and its image) that
// ships with KRP or another plugin there, and set font= in the ini if the name differs.
static char  g_font[260]   = "font.fnt";
static float g_x = 24, g_y = 24;      // pixels from top-left at 1080p
static float g_scale = 1.0f;          // overall size
static int   g_maxRows = 16;
static int   g_toggleKey = VK_F9;     // show / hide
static int   g_modeKey   = VK_F10;    // gap-to-leader / interval
static bool  g_visible = true, g_interval = false;

// ---- Piboso structs (copied from krp_example.c, only the ones used) ----
typedef struct { int m_iType; char m_szName[100]; char m_szTrackName[100]; float m_fTrackLength; } SRaceEvent;
typedef struct { int m_iRaceNum; char m_szName[100]; char m_szKartName[100]; char m_szKartShortName[100];
                 char m_szCategory[100]; int m_iUnactive; int m_iNumberOfGears; int m_iMaxRPM; } SRaceAddEntry;
typedef struct { int m_iRaceNum; } SRaceRemoveEntry;
typedef struct { int m_iSession, m_iSessionSeries, m_iGroup1, m_iGroup2, m_iSessionState, m_iSessionLength,
                 m_iSessionNumLaps, m_iNumEntries; int m_aiEntries[50]; int m_aiGrid[50]; int m_iConditions;
                 float m_fAirTemperature, m_fTrackTemperature; } SRaceSession;
typedef struct { int m_iSession, m_iSessionSeries, m_iSessionState, m_iSessionLength; } SRaceSessionState;
typedef struct { int m_iSession, m_iSessionSeries, m_iRaceNum, m_iLapNum, m_iInvalid, m_iLapTime;
                 int m_aiSplit[2]; float m_fSpeed; int m_iBest; } SRaceLap;
typedef struct { int m_iSession, m_iSessionSeries, m_iSessionState, m_iSessionTime, m_iNumEntries; } SRaceClassification;
typedef struct { int m_iRaceNum, m_iState, m_iBestLap; float m_fBestSpeed; int m_iBestLapNum, m_iNumLaps,
                 m_iGap, m_iGapLaps, m_iPenalty, m_iPit; } SRaceClassEntry;
typedef struct { float m_aafPos[4][2]; int m_iSprite; unsigned long m_ulColor; } SPluginQuad_t;
typedef struct { char m_szString[100]; float m_afPos[2]; int m_iFont; float m_fSize; int m_iJustify;
                 unsigned long m_ulColor; } SPluginString_t;

// ---- State ----
struct Driver { std::string name, cat, kart; int lastLap = 0; int lastBest = 0; int startPos = 0;
                int gears = 0, maxRpm = 0; long long sumLapMs = 0; int lapCount = 0; double sumSpeed = 0; int speedCount = 0; };
struct Row { int num, state, bestLap, laps, gap, gapLaps, pit; };
static std::map<int, Driver> g_drivers;
static std::vector<Row> g_rows;
static std::string g_track, g_sessionName = "Session";
static int g_sessionNum = 0, g_numLaps = 0, g_sessionTime = 0;
static int g_fastestMs = 0, g_fastestNum = 0;
static DWORD g_popupUntil = 0;
static SPluginQuad_t g_quads[400];
static SPluginString_t g_strs[200];
static int g_nq, g_ns;
struct Anim { float y = 0; int prevIdx = -1; int dir = 0; DWORD flashT = 0; };   // smooth slide + overtake flash
static std::map<int, Anim> g_anim;
static DWORD g_lastTick = 0;
static int g_kcMode = 0;               // style 2, F10 cycles: interval, leader, fastest lap, kart, tyre, engine, avg speed
static float g_trackLen = 0;          // metres, from RaceEvent
static char g_tyreText[64] = "", g_engineText[64] = "";   // KRP does not send tyre or engine names: optional ini text
static int g_sessLen = 0, g_style = 1, g_kcRemaining = 1;   // style 1 = original board, 2 = Kart Chaser look
static int g_sessN = 0, g_sessEntries[50], g_sessGrid[50];
static bool g_gridOn = false; static DWORD g_gridT0 = 0; static int g_gridPeriod = -1;
static std::vector<int> g_grid;                 // race numbers in grid order
static float g_gridScale = 1.0f; static int g_gridKey = 122 /*F11*/, g_every = 5000;

// Grid order before the race. KRP's RaceSession gives m_aiEntries and m_aiGrid; the header does not say whether
// m_aiGrid holds race numbers in grid order or a grid position per entry, so both layouts are handled.
// If neither fits, the order in which karts first appeared in the classification is used.
static std::vector<int> BuildGrid() {
    std::vector<int> g; int n = g_sessN;
    if (n > 0) {
        std::vector<int> a(g_sessEntries, g_sessEntries + n), b(g_sessGrid, g_sessGrid + n), as = a, bs = b;
        std::sort(as.begin(), as.end()); std::sort(bs.begin(), bs.end());
        if (as == bs) g = b;
        else {
            std::vector<int> pos(n, -1); bool ok = true; int mn = bs[0];
            for (int i = 0; i < n && ok; i++) { int q = b[i] - mn; if (q < 0 || q >= n || pos[q] != -1) ok = false; else pos[q] = a[i]; }
            if (ok) g = pos;
        }
    }
    if (g.empty()) {
        std::vector<std::pair<int, int>> v;
        for (auto &kv : g_drivers) if (kv.second.startPos > 0) v.push_back({kv.second.startPos, kv.first});
        std::sort(v.begin(), v.end());
        for (auto &pr : v) g.push_back(pr.second);
    }
    if (g.empty()) for (auto &r : g_rows) g.push_back(r.num);
    return g;
}

static void ClampStr(char *dst, const char *src, size_t n) { strncpy(dst, src, n - 1); dst[n - 1] = 0; }
static std::string FmtTime(int ms) {
    if (ms <= 0) return "--";
    char b[32]; int m = ms / 60000; double s = (ms % 60000) / 1000.0;
    if (m) snprintf(b, sizeof b, "%d:%06.3f", m, s); else snprintf(b, sizeof b, "%.3f", s);
    return b;
}
static std::string FmtClock(int ms) {
    if (ms < 0) ms = 0;
    int t = ms / 1000; char b[24]; snprintf(b, sizeof b, "%02d:%02d:%02d", t / 3600, (t / 60) % 60, t % 60); return b;
}
static std::string FmtMS(int ms) {
    if (ms < 0) ms = 0;
    int t = ms / 1000; char b[24]; snprintf(b, sizeof b, "%02d:%02d", t / 60, t % 60); return b;
}
static const char *SessName(int s) {
    static const char *n[] = {"Testing", "Practice", "Qualify", "Warmup", "Qualify Heat", "Second Chance", "Prefinal", "Final"};
    return (s >= 0 && s <= 7) ? n[s] : "Race";
}
static std::string Upper(std::string s) { for (auto &c : s) c = (char)toupper((unsigned char)c); return s; }

// ---- Colors (ABGR) ----
static unsigned long ABGR(int r, int g, int b, int a = 255) { return ((unsigned long)a << 24) | (b << 16) | (g << 8) | r; }
static const unsigned long C_PANEL = ABGR(16, 20, 29, 235), C_ROW1 = ABGR(23, 29, 42, 235), C_ROW2 = ABGR(29, 36, 51, 235),
    C_POS = ABGR(11, 14, 21, 245), C_SIG = ABGR(255, 212, 0), C_TXT = ABGR(242, 245, 250), C_DIM = ABGR(141, 152, 174),
    C_PURPLE = ABGR(180, 92, 255), C_GREEN = ABGR(47, 209, 107), C_CYAN = ABGR(39, 196, 255), C_RED = ABGR(255, 77, 77),
    C_BLACK = ABGR(17, 17, 17), C_NAVY = ABGR(10, 22, 50, 240), C_BLUE1 = ABGR(27, 80, 152, 230), C_BLUE2 = ABGR(20, 66, 134, 230),
    C_UP = ABGR(47, 158, 68), C_DN = ABGR(214, 48, 49), C_EQ = ABGR(139, 149, 165), C_WHITEBOX = ABGR(238, 242, 248),
    C_GOLD = ABGR(240, 192, 80), C_YELLOW = ABGR(255, 212, 0), C_LIME = ABGR(34, 197, 94), C_INK = ABGR(10, 22, 50),
    C_MINT = ABGR(27, 255, 142), C_BODY = ABGR(28, 72, 124, 225), C_BAR = ABGR(13, 40, 92), C_STRIP = ABGR(20, 54, 108),
    C_LIGHT = ABGR(190, 210, 235), C_OUT = ABGR(255, 255, 255, 210),
    C_LBHDR = ABGR(24, 24, 24, 235), C_LBPOS = ABGR(8, 8, 8, 245), C_LBAMBER = ABGR(234, 169, 26), C_LBN1 = ABGR(48, 48, 48, 235),
    C_LBN2 = ABGR(33, 33, 33, 235), C_LBGAP = ABGR(16, 16, 16, 245), C_LBTITLE = ABGR(74, 74, 74, 245), C_LBFL = ABGR(192, 38, 211),
    C_KABACK = ABGR(10, 10, 10, 110), C_KAHDRM = ABGR(78, 16, 11, 225), C_KABORDER = ABGR(211, 58, 36), C_KAHDR1 = ABGR(116, 25, 15), C_KAHDR2 = ABGR(42, 9, 7),
    C_KAORANGE = ABGR(245, 166, 35), C_KAROW = ABGR(20, 20, 20, 120), C_KASEP = ABGR(108, 38, 32), C_KABOX = ABGR(138, 47, 39),
    C_KAPOS = ABGR(224, 86, 58), C_KCDARK = ABGR(6, 9, 15, 245), C_KCCYAN = ABGR(14, 143, 174), C_KCWHITE = ABGR(241, 241, 241), C_KCGREEN = ABGR(47, 210, 74), C_KCBLUE = ABGR(29, 159, 228),
    C_KCROW1 = ABGR(5, 8, 15, 245), C_KCROW2 = ABGR(11, 16, 27, 245);
static unsigned long KartColor(int n) {   // stable colour per race number
    static const unsigned long p[] = {ABGR(255,106,0), ABGR(39,196,255), ABGR(230,50,90), ABGR(47,209,107), ABGR(180,92,255),
        ABGR(255,212,0), ABGR(255,255,255), ABGR(255,158,199), ABGR(0,209,178), ABGR(138,160,255), ABGR(192,255,62), ABGR(255,77,77)};
    return p[(n < 0 ? -n : n) % 12];
}

// ---- Screen geometry: layout in 1080p pixels, converted to 0..1 ----
static float g_ar = 16.0f / 9.0f;
static float NX(float px) { return px / (1080.0f * g_ar); }
static float NY(float py) { return py / 1080.0f; }
static float g_lockLeft = -1e9f;          // when set (pixels), the left edge is vertical at this x instead of slanted
static float g_skewK = 0, g_skewCY = 0;   // slant: top edge shifts right, about the line y = g_skewCY
static float g_clip0 = -1e9f, g_clip1 = 1e9f;   // vertical clip (pixels) used by the sliding grid
static void Rect(float x, float y, float w, float h, unsigned long col) {
    if (g_nq >= 400) return;
    float cy0 = std::max(y, g_clip0), cy1 = std::min(y + h, g_clip1);
    if (cy1 <= cy0) return;
    y = cy0; h = cy1 - cy0;
    SPluginQuad_t &q = g_quads[g_nq++];
    float kt = g_skewK * (g_skewCY - y), kb = g_skewK * (g_skewCY - (y + h));
    float y0 = NY(y), y1 = NY(y + h);
    q.m_aafPos[0][0] = NX(g_lockLeft > -1e8f ? g_lockLeft : x + kt);     q.m_aafPos[0][1] = y0;   // top-left, counter-clockwise
    q.m_aafPos[1][0] = NX(g_lockLeft > -1e8f ? g_lockLeft : x + kb);     q.m_aafPos[1][1] = y1;
    q.m_aafPos[2][0] = NX(x + w + kb); q.m_aafPos[2][1] = y1;
    q.m_aafPos[3][0] = NX(x + w + kt); q.m_aafPos[3][1] = y0;
    q.m_iSprite = 0; q.m_ulColor = col;
}
static void Tri(float x, float y, float w, float h, bool up, unsigned long col) {
    if (g_nq >= 400) return;
    SPluginQuad_t &q = g_quads[g_nq++];
    float x0 = NX(x), x1 = NX(x + w), xm = NX(x + w / 2), y0 = NY(y), y1 = NY(y + h);
    if (up) { q.m_aafPos[0][0] = xm; q.m_aafPos[0][1] = y0; q.m_aafPos[1][0] = x0; q.m_aafPos[1][1] = y1;
              q.m_aafPos[2][0] = x1; q.m_aafPos[2][1] = y1; q.m_aafPos[3][0] = xm; q.m_aafPos[3][1] = y0; }
    else    { q.m_aafPos[0][0] = x0; q.m_aafPos[0][1] = y0; q.m_aafPos[1][0] = xm; q.m_aafPos[1][1] = y1;
              q.m_aafPos[2][0] = xm; q.m_aafPos[2][1] = y1; q.m_aafPos[3][0] = x1; q.m_aafPos[3][1] = y0; }
    q.m_iSprite = 0; q.m_ulColor = col;
}
static void Text(const std::string &s, float x, float y, float size, int justify, unsigned long col) {
    if (g_ns >= 200) return;
    if (y < g_clip0 || y + size > g_clip1) return;   // text cannot be cut, so it is hidden unless fully inside
    SPluginString_t &t = g_strs[g_ns++];
    ClampStr(t.m_szString, s.c_str(), sizeof t.m_szString);
    t.m_afPos[0] = NX(x); t.m_afPos[1] = NY(y);
    t.m_iFont = 1; t.m_fSize = NY(size); t.m_iJustify = justify; t.m_ulColor = col;
}

static void LoadIni() {
    char path[MAX_PATH] = {0};
    HMODULE self = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCSTR)&LoadIni, &self);
    GetModuleFileNameA(self, path, MAX_PATH);
    char *dot = strrchr(path, '.'); if (dot) strcpy(dot, ".ini");
    char b[64];
    GetPrivateProfileStringA("board", "font", g_font, g_font, sizeof g_font, path);
    g_x = (float)GetPrivateProfileIntA("board", "x", (int)g_x, path);
    g_y = (float)GetPrivateProfileIntA("board", "y", (int)g_y, path);
    g_maxRows = GetPrivateProfileIntA("board", "rows", g_maxRows, path);
    g_maxRows = std::max(3, std::min(40, g_maxRows));
    GetPrivateProfileStringA("board", "scale", "1.0", b, sizeof b, path); g_scale = (float)atof(b);
    if (g_scale < 0.4f || g_scale > 3.0f) g_scale = 1.0f;
    g_toggleKey = GetPrivateProfileIntA("board", "toggle_key", g_toggleKey, path);
    g_modeKey = GetPrivateProfileIntA("board", "mode_key", g_modeKey, path);
    g_gridKey = GetPrivateProfileIntA("board", "grid_key", g_gridKey, path);
    GetPrivateProfileStringA("board", "grid_scale", "1.0", b, sizeof b, path); g_gridScale = (float)atof(b);
    if (g_gridScale < 0.4f || g_gridScale > 2.0f) g_gridScale = 1.0f;
    { int st = (int)GetPrivateProfileIntA("board", "style", g_style, path); g_style = (st >= 2 && st <= 4) ? st : 1; }
    g_kcRemaining = (int)GetPrivateProfileIntA("board", "kc_timer", g_kcRemaining, path) != 0;
    GetPrivateProfileStringA("board", "tyre", "", g_tyreText, sizeof g_tyreText, path);
    GetPrivateProfileStringA("board", "engine", "", g_engineText, sizeof g_engineText, path);
    g_every = 1000 * std::max(2, std::min(30, (int)GetPrivateProfileIntA("board", "grid_every", 5, path)));
}

static bool GameFocused(RECT *rc) {
    HWND h = GetForegroundWindow(); DWORD pid = 0;
    if (!h) return false;
    GetWindowThreadProcessId(h, &pid);
    if (pid != GetCurrentProcessId()) return false;
    GetClientRect(h, rc);
    return true;
}
static void PollKeys(bool focused) {
    static bool t0 = false, m0 = false;
    bool t = focused && (GetAsyncKeyState(g_toggleKey) & 0x8000), m = focused && (GetAsyncKeyState(g_modeKey) & 0x8000);
    if (t && !t0) g_visible = !g_visible;
    if (m && !m0) { g_interval = !g_interval; g_kcMode = (g_kcMode + 1) % 7; }
    t0 = t; m0 = m;
    static bool gk0 = false;
    bool gk = focused && (GetAsyncKeyState(g_gridKey) & 0x8000);
    if (gk && !gk0) { g_gridOn = !g_gridOn; if (g_gridOn) { g_gridT0 = GetTickCount(); g_gridPeriod = -1; } }
    gk0 = gk;
}

// ================= Exports required by KRP =================
EXPORT char *GetModID() { return (char *)"krp"; }
EXPORT int GetModDataVersion() { return 6; }
EXPORT int GetInterfaceVersion() { return 9; }
EXPORT int Startup(char *) { LoadIni(); return 3; }
EXPORT void Shutdown() {}

// ================= Race data (all karts in the session) =================
EXPORT void RaceEvent(void *d, int) { auto *e = (SRaceEvent *)d; g_track = e->m_szTrackName; g_trackLen = e->m_fTrackLength; g_drivers.clear(); g_rows.clear(); g_anim.clear(); g_fastestMs = 0; g_fastestNum = 0; }
EXPORT void RaceDeinit() { g_drivers.clear(); g_rows.clear(); g_anim.clear(); }
EXPORT void RaceAddEntry(void *d, int) {
    auto *e = (SRaceAddEntry *)d;
    g_drivers[e->m_iRaceNum].name = e->m_szName; g_drivers[e->m_iRaceNum].cat = e->m_szCategory; g_drivers[e->m_iRaceNum].kart = e->m_szKartName;
    g_drivers[e->m_iRaceNum].gears = e->m_iNumberOfGears; g_drivers[e->m_iRaceNum].maxRpm = e->m_iMaxRPM;
}
EXPORT void RaceRemoveEntry(void *d, int) { g_drivers.erase(((SRaceRemoveEntry *)d)->m_iRaceNum); }
EXPORT void RaceSession(void *d, int) {
    auto *s = (SRaceSession *)d;
    g_sessLen = s->m_iSessionLength;
    g_sessN = std::max(0, std::min(50, s->m_iNumEntries));   // keep the grid data for the starting-grid view
    for (int i = 0; i < g_sessN; i++) { g_sessEntries[i] = s->m_aiEntries[i]; g_sessGrid[i] = s->m_aiGrid[i]; }
    g_sessionNum = s->m_iSession; g_sessionName = SessName(s->m_iSession); g_numLaps = s->m_iSessionNumLaps;
    g_fastestMs = 0; g_fastestNum = 0;
    for (auto &kv : g_drivers) kv.second.startPos = 0;   // start positions are re-captured per session
}
EXPORT void RaceSessionState(void *d, int) { g_sessLen = ((SRaceSessionState *)d)->m_iSessionLength; }
EXPORT void RaceLap(void *d, int) {
    auto *l = (SRaceLap *)d;
    Driver &dr = g_drivers[l->m_iRaceNum];
    dr.lastLap = l->m_iInvalid ? 0 : l->m_iLapTime;
    dr.lastBest = l->m_iInvalid ? 0 : l->m_iBest;
    if (!l->m_iInvalid && l->m_iLapTime > 0) {     // running totals for the average-speed view
        dr.sumLapMs += l->m_iLapTime; dr.lapCount++;
        if (l->m_fSpeed > 0) { dr.sumSpeed += l->m_fSpeed; dr.speedCount++; }
    }
    if (!l->m_iInvalid && l->m_iBest == 2) { g_fastestMs = l->m_iLapTime; g_fastestNum = l->m_iRaceNum; g_popupUntil = GetTickCount() + 5000; }
}
EXPORT void RaceClassification(void *d, int, void *arr, int elemSize) {
    auto *c = (SRaceClassification *)d;
    g_sessionTime = c->m_iSessionTime;
    g_rows.clear();
    if (elemSize < (int)sizeof(SRaceClassEntry)) return;   // struct skew between game versions: show nothing rather than garbage
    int n = c->m_iNumEntries; if (n < 0) n = 0; if (n > 100) n = 100;
    for (int i = 0; i < n; i++) {
        auto *e = (SRaceClassEntry *)((char *)arr + (size_t)i * elemSize);
        g_rows.push_back({e->m_iRaceNum, e->m_iState, e->m_iBestLap, e->m_iNumLaps, e->m_iGap, e->m_iGapLaps, e->m_iPit});
        Driver &dr = g_drivers[e->m_iRaceNum];
        if (dr.startPos == 0) dr.startPos = i + 1;   // first position seen = start position
    }
}

// ================= Drawing =================
EXPORT int DrawInit(int *numSprites, char **spriteName, int *numFonts, char **fontName) {
    static char none[2] = {0, 0};
    *numSprites = 0; *spriteName = none;
    *numFonts = 1; *fontName = g_font;     // single zero-terminated name
    return 0;
}

static float Clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
static unsigned long A(unsigned long c, float f) { unsigned a = (unsigned)(((c >> 24) & 255) * f); return (c & 0x00FFFFFF) | (a << 24); }

// Starting grid: 3 rows (6 karts) per page, changes page every grid_every seconds.
// Each page slides in from the bottom row by row, the cards fill in, then the page slides up and out.
static void DrawGrid() {
    const float S = g_gridScale, PW = 940 * S, HDR = 52 * S, BH = 624 * S;
    const float PX = (1080.0f * g_ar - PW) / 2, PY = (1080.0f - HDR - BH) / 2, BT = PY + HDR;
    DWORD el = GetTickCount() - g_gridT0;
    int period = (int)(el / (DWORD)g_every);
    if (period != g_gridPeriod) { g_gridPeriod = period; g_grid = BuildGrid(); }
    int total = (int)g_grid.size(), pages = std::max(1, (total + 5) / 6), page = period % pages;
    float P = g_every / 1000.0f, t = (el % (DWORD)g_every) / 1000.0f;

    Rect(PX, PY, PW, HDR, C_MINT);
    Text(g_sessionName, PX + 36 * S, PY + 17 * S, 17 * S, 0, C_INK);
    Text("OK", PX + PW - 36 * S, PY + 17 * S, 17 * S, 2, C_INK);
    Rect(PX, BT, PW, BH, C_BODY);
    g_clip0 = BT; g_clip1 = BT + BH;

    float xo = Clamp01((t - (P - 0.8f)) / 0.65f), dyOut = -xo * xo * xo * BH * 1.05f;
    auto rowState = [&](int r, float *dy, float *fill) {
        float e = Clamp01((t - 0.12f * r) / 0.7f), inv = 1.0f - e;
        *dy = inv * inv * inv * BH * 0.95f + dyOut;
        *fill = Clamp01((e - 0.5f) / 0.4f);
    };
    float dy0, f0; rowState(0, &dy0, &f0);
    for (int s2 = 0; s2 < 2; s2++)                                   // faint chequered strips
        for (int rr = 0; rr < 2; rr++) for (int cc = 0; cc < 30; cc++)
            if (((rr + cc) & 1) == 0) Rect(PX + ((s2 ? 516 : 93) + cc * 11.5f) * S, BT + (10 + rr * 11.5f) * S + dy0, 11.5f * S, 11.5f * S, ABGR(255, 255, 255, 45));

    auto Card = [&](int idx, float cx, float cy, float f) {
        int num = g_grid[idx]; auto it = g_drivers.find(num);
        bool known = it != g_drivers.end();
        std::string nm = known ? it->second.name : "Kart " + std::to_string(num);
        std::string kt = known ? it->second.kart : "", en = known ? it->second.cat : "";
        if (nm.size() > 22) nm.resize(22);
        if (kt.size() > 24) kt.resize(24);
        if (en.size() > 16) en.resize(16);
        const float th = 1.5f * S, h = 100 * S, w = 402 * S;
        Rect(cx, cy, w, th, C_OUT); Rect(cx, cy + h - th, w, th, C_OUT); Rect(cx, cy, th, h, C_OUT); Rect(cx + w - th, cy, th, h, C_OUT);
        Rect(cx + 2 * S, cy + 2 * S, 398 * S, 44 * S, A(C_BAR, f));
        Rect(cx + 2 * S, cy + 50 * S, 398 * S, 36 * S, A(C_STRIP, f));
        Text(std::to_string(idx + 1), cx + 34 * S, cy + 8 * S, 30 * S, 1, A(C_TXT, f));
        Rect(cx + 64 * S, cy + 5 * S, 48 * S, 38 * S, A(C_YELLOW, f));
        std::string ns = std::to_string(num);
        Text(ns, cx + 88 * S, cy + (ns.size() > 2 ? 14 : 12) * S, (ns.size() > 2 ? 18 : 22) * S, 1, A(C_BLACK, f));
        Text(nm, cx + 120 * S, cy + 12 * S, 22 * S, 0, A(C_TXT, f));
        Text(kt, cx + 26 * S, cy + 59 * S, 15 * S, 0, A(C_TXT, f));
        Text(en, cx + 388 * S, cy + 60 * S, 14 * S, 2, A(C_LIGHT, f));
    };
    static const float LY[3] = {101, 296, 476}, RY[3] = {149, 331, 518};
    for (int r = 0; r < 3; r++) {
        float dy, f; rowState(r, &dy, &f);
        int li = page * 6 + r * 2, ri = li + 1;
        if (li < total) {
            Card(li, PX + 36 * S, BT + LY[r] * S + dy, f);
            Text("ROW " + std::to_string(page * 3 + r + 1), PX + 471 * S, BT + ((LY[r] + RY[r]) / 2 + 26) * S + dy, 13 * S, 1, C_TXT);
        }
        if (ri < total) Card(ri, PX + 510 * S, BT + RY[r] * S + dy, f);
    }
    if (total == 0) Text("Starting grid not available yet", PX + PW / 2, BT + BH / 2 - 10 * S, 20 * S, 1, C_TXT);
    g_clip0 = -1e9f; g_clip1 = 1e9f;
}

static const char *kModeNames[7] = {"INTERVAL", "LEADER", "FASTEST LAP", "KART", "TYRE", "ENGINE", "AVG SPEED"};
// Text for the right-hand column in style 2 when F10 is on one of the info views.
static std::string InfoText(int mode, const Row &r, const Driver *d) {
    char b[48]; std::string t;
    switch (mode) {
    case 2: return FmtTime(r.bestLap);
    case 3: t = (d && !d->kart.empty()) ? d->kart : "--"; if (t.size() > 14) t.resize(14); return t;
    case 4: return g_tyreText[0] ? g_tyreText : "n/a";
    case 5:
        if (g_engineText[0]) return g_engineText;
        if (d && d->gears > 0) { snprintf(b, sizeof b, "%dG %drpm", d->gears, d->maxRpm); return b; }
        return "--";
    case 6:
        if (d && d->lapCount > 0 && g_trackLen > 0) {      // track length / average lap time
            double v = g_trackLen / (d->sumLapMs / (double)d->lapCount / 1000.0);
            snprintf(b, sizeof b, "%.1f km/h", v * 3.6); return b;
        }
        if (d && d->speedCount > 0) { snprintf(b, sizeof b, "%.1f km/h", d->sumSpeed / d->speedCount * 3.6); return b; }
        return "--";
    }
    return "";
}
// Style 2: cyan class bar, session bar with timer, then blue position / yellow number / name / gap rows, all slanted.
static void DrawKC() {
    const float S = g_scale, W = 340 * S, X = g_x, Y = g_y, TH = 40 * S, HH = 32 * S, RH = 30 * S, PITCH = 32 * S;
    const float SK = 0.21f;                                        // slant, about 12 degrees
    int rows = std::min<int>((int)g_rows.size(), g_maxRows);
    std::string cls = "KART";
    auto lead = g_drivers.find(g_rows[0].num);
    if (lead != g_drivers.end() && !lead->second.cat.empty()) cls = lead->second.cat;
    g_skewK = SK;
    g_lockLeft = X + 4.3f * S;                                       // straight left edge, slanted right edge
    g_skewCY = Y + TH / 2; Rect(X, Y, W, TH, C_KCCYAN); g_lockLeft = -1e9f;
    Text(Upper(cls), X + W / 2, Y + 4 * S, 30 * S, 1, C_TXT);
    Text(kModeNames[g_kcMode], X + W - 22 * S, Y + 14 * S, 12 * S, 2, C_TXT);   // which F10 view is showing
    float hy = Y + TH;
    g_skewCY = hy + HH / 2; g_lockLeft = X + 4.3f * S; Rect(X, hy, W - 112 * S, HH, C_KCDARK); g_lockLeft = -1e9f;
    Text(Upper(g_sessionName), X + 14 * S, hy + 6 * S, 20 * S, 0, C_TXT);
    Rect(X + W - 110 * S, hy, 110 * S, HH, C_KCGREEN);
    int tms = g_sessionTime;                                       // remaining if the session has a length, otherwise elapsed
    if (g_kcRemaining && g_sessLen > 0) tms = g_sessLen - g_sessionTime;
    Text(FmtClock(tms), X + W - 55 * S, hy + 6 * S, 20 * S, 1, C_BLACK);

    DWORD now = GetTickCount();
    float dt = g_lastTick ? (now - g_lastTick) / 1000.0f : 0.016f;
    if (dt > 0.1f) dt = 0.1f;
    g_lastTick = now;
    const float k = std::min(1.0f, dt * 9.0f), top = hy + HH + 3 * S;
    for (int i = 0; i < rows; i++) {
        const Row &r = g_rows[i];
        Anim &a = g_anim[r.num];
        if (a.prevIdx < 0) { a.y = (float)i; a.prevIdx = i; }
        else if (i != a.prevIdx) { a.dir = i < a.prevIdx ? 1 : -1; a.flashT = now; a.prevIdx = i; }
        a.y += ((float)i - a.y) * k;
        float y = top + a.y * PITCH;
        g_skewCY = y + RH / 2;
        auto it = g_drivers.find(r.num);
        std::string name = Upper(it != g_drivers.end() ? it->second.name : "KART " + std::to_string(r.num));
        const bool info = g_kcMode >= 2;
        if (name.size() > (size_t)(info ? 9 : 12)) name.resize(info ? 9 : 12);

        g_lockLeft = X + 4.3f * S; Rect(X, y, 42 * S, RH, C_KCBLUE); g_lockLeft = -1e9f;
        Text(std::to_string(i + 1), X + 21 * S, y + 4 * S, 22 * S, 1, C_TXT);
        Rect(X + 44 * S, y, 54 * S, RH, C_YELLOW);
        Text(std::to_string(r.num), X + 71 * S, y + 5 * S, 20 * S, 1, C_BLACK);
        Rect(X + 100 * S, y, W - 100 * S, RH, (i & 1) ? C_KCROW2 : C_KCROW1);
        Text(name, X + 110 * S, y + 4 * S, 21 * S, 0, r.pit ? C_CYAN : C_TXT);

        std::string g; unsigned long gc = C_TXT;
        if (info) g = InfoText(g_kcMode, r, it != g_drivers.end() ? &it->second : nullptr);
        else if (r.state == 1) { g = "DNS"; gc = C_RED; } else if (r.state == 2) { g = "OUT"; gc = C_RED; } else if (r.state == 3) { g = "DSQ"; gc = C_RED; }
        else if (r.pit) { g = "PIT"; gc = C_CYAN; }
        else if (i == 0) g = std::to_string(r.laps) + " Laps";
        else if (r.gapLaps > 0) g = "+" + std::to_string(r.gapLaps) + (r.gapLaps == 1 ? " Lap" : " Laps");
        else { int ms = g_kcMode == 0 ? r.gap - g_rows[i - 1].gap : r.gap; char b[24]; snprintf(b, sizeof b, "+%.3f", ms / 1000.0); g = b; }
        Text(g, X + W - 10 * S, y + (info ? 9 : 8) * S, (info ? 13 : 14) * S, 2, gc);

        DWORD age = now - a.flashT;                                // overtake flash, same as style 1
        if (a.dir != 0 && age < 1500) {
            float f = 1.0f - (float)age / 1500.0f;
            if (a.dir > 0) { Rect(X + 44 * S, y, W - 44 * S, RH, ABGR(60, 255, 130, (int)(170 * f))); Rect(X - 5 * S, y, 4 * S, RH, ABGR(60, 255, 130, (int)(255 * f))); }
            else Rect(X + 44 * S, y, W - 44 * S, RH, ABGR(214, 48, 49, (int)(130 * f)));
        }
    }
    g_skewK = 0;
}

// Style 3: tall tower - red header (class + timer), then position / kart number / short name ("J. LAR") rows.
static std::string ShortName(const std::string &n) {
    std::vector<std::string> p; std::string cur;
    for (char c : n) { if (c == ' ') { if (!cur.empty()) { p.push_back(cur); cur.clear(); } } else cur += c; }
    if (!cur.empty()) p.push_back(cur);
    if (p.empty()) return "";
    if (p.size() < 2) return Upper(p[0].substr(0, 6));
    return Upper(p[0].substr(0, 1) + ". " + p.back().substr(0, 3));
}
// Rounded box built from stacked strips (KRP can only draw straight-edged quads).
static void RoundRect(float x, float y, float w, float h, float r, int n, unsigned long col) {
    if (r * 2 > h) r = h / 2;
    if (r * 2 > w) r = w / 2;
    Rect(x, y + r, w, h - 2 * r, col);
    for (int i = 0; i < n; i++) {
        float t = (n - i - 0.5f) / n, inset = r * (1.0f - std::sqrt(1.0f - t * t)), sh = r / n;
        Rect(x + inset, y + i * sh, w - 2 * inset, sh, col);                    // top corners
        Rect(x + inset, y + h - (i + 1) * sh, w - 2 * inset, sh, col);          // bottom corners
    }
}
static void DrawKA() {
    const float S = g_scale, W = 150 * S, X = g_x, Y = g_y, HH = 58 * S, RH = 29 * S, PITCH = 30 * S;
    int rows = std::min<int>((int)g_rows.size(), std::max(g_maxRows, 20));
    std::string cls = "KART";
    auto lead = g_drivers.find(g_rows[0].num);
    if (lead != g_drivers.end() && !lead->second.cat.empty()) cls = lead->second.cat;
    RoundRect(X - 6 * S, Y - 6 * S, W + 12 * S, HH + 8 * S + rows * PITCH + 12 * S + 6 * S, 18 * S, 6, C_KABACK);
    RoundRect(X, Y, W, HH, 16 * S, 6, C_KABORDER);
    RoundRect(X + 2 * S, Y + 2 * S, W - 4 * S, HH - 4 * S, 14 * S, 6, C_KAHDRM);
    Text(Upper(cls), X + 16 * S, Y + 6 * S, 24 * S, 0, C_KAORANGE);
    int tms = g_sessionTime;                                       // remaining if the session has a length, otherwise elapsed
    if (g_kcRemaining && g_sessLen > 0) tms = g_sessLen - g_sessionTime;
    Text(FmtMS(tms), X + 16 * S, Y + 30 * S, 24 * S, 0, C_TXT);

    DWORD now = GetTickCount();
    float dt = g_lastTick ? (now - g_lastTick) / 1000.0f : 0.016f;
    if (dt > 0.1f) dt = 0.1f;
    g_lastTick = now;
    const float k = std::min(1.0f, dt * 9.0f), top = Y + HH + 8 * S;
    for (int i = 0; i < rows; i++) {
        const Row &r = g_rows[i];
        Anim &a = g_anim[r.num];
        if (a.prevIdx < 0) { a.y = (float)i; a.prevIdx = i; }
        else if (i != a.prevIdx) { a.dir = i < a.prevIdx ? 1 : -1; a.flashT = now; a.prevIdx = i; }
        a.y += ((float)i - a.y) * k;
        float y = top + a.y * PITCH;
        auto it = g_drivers.find(r.num);
        std::string name = it != g_drivers.end() ? ShortName(it->second.name) : "KART";
        unsigned long nc = r.state ? C_RED : r.pit ? C_CYAN : C_TXT;

        Rect(X, y, W, RH, C_KAROW);
        Rect(X, y + RH, W, 1 * S, C_KASEP);
        Text(std::to_string(i + 1), X + 12 * S, y + 8 * S, 13 * S, 1, C_KAPOS);
        RoundRect(X + 24 * S, y + 4 * S, 40 * S, 21 * S, 6 * S, 3, C_KABOX);
        Text(std::to_string(r.num), X + 44 * S, y + 5 * S, 16 * S, 1, C_TXT);
        Text(name, X + 72 * S, y + 6 * S, 17 * S, 0, nc);

        DWORD age = now - a.flashT;                                // overtake flash
        if (a.dir != 0 && age < 1500) {
            float f = 1.0f - (float)age / 1500.0f;
            Rect(X, y, W, RH, a.dir > 0 ? ABGR(60, 255, 130, (int)(150 * f)) : ABGR(214, 48, 49, (int)(110 * f)));
        }
    }
}

// Style 4: leaderboard - timer header, black position, amber kart number, name, gap/info cell, FL tag for the fastest lap.
static std::string LBName(const std::string &full) {
    std::vector<std::string> p; std::string cur;
    for (char c : full) { if (c == ' ') { if (!cur.empty()) { p.push_back(cur); cur.clear(); } } else cur += c; }
    if (!cur.empty()) p.push_back(cur);
    if (p.empty()) return "";
    if (p.size() < 2) return Upper(p[0]);
    std::string sur;
    for (size_t k = 1; k < p.size(); k++) sur += (k > 1 ? " " : "") + p[k];
    sur = Upper(sur);
    std::string r = (p[0].size() + 1 + sur.size() > 15) ? Upper(p[0].substr(0, 1)) + "." + sur : p[0] + " " + sur;
    if (r.size() > 19) r.resize(19);
    return r;
}
static void DrawLB() {
    const float S = g_scale, W = 300 * S, X = g_x + 28 * S, Y = g_y, HH = 34 * S, RH = 30 * S, PITCH = 31 * S;
    int rows = std::min<int>((int)g_rows.size(), g_maxRows);
    const bool info = g_kcMode >= 2;
    const float GW = (info ? 112 : 76) * S;                      // width of the right-hand cell

    Rect(X, Y, W, HH, C_LBHDR);
    int tms = g_sessionTime;                                       // remaining if the session has a length, otherwise elapsed
    if (g_kcRemaining && g_sessLen > 0) tms = g_sessLen - g_sessionTime;
    std::string head = g_numLaps > 0 ? "LAP " + std::to_string(std::min(g_rows[0].laps + 1, g_numLaps)) + "/" + std::to_string(g_numLaps) : FmtMS(tms);
    Text(head, X + W / 2, Y + 6 * S, 21 * S, 1, C_TXT);
    if (info) Text(kModeNames[g_kcMode], X + W - 8 * S, Y + 12 * S, 11 * S, 2, C_DIM);

    DWORD now = GetTickCount();
    float dt = g_lastTick ? (now - g_lastTick) / 1000.0f : 0.016f;
    if (dt > 0.1f) dt = 0.1f;
    g_lastTick = now;
    const float k = std::min(1.0f, dt * 9.0f), top = Y + HH + 2 * S;
    for (int i = 0; i < rows; i++) {
        const Row &r = g_rows[i];
        Anim &a = g_anim[r.num];
        if (a.prevIdx < 0) { a.y = (float)i; a.prevIdx = i; }
        else if (i != a.prevIdx) { a.dir = i < a.prevIdx ? 1 : -1; a.flashT = now; a.prevIdx = i; }
        a.y += ((float)i - a.y) * k;
        float y = top + a.y * PITCH;
        auto it = g_drivers.find(r.num);
        std::string name = it != g_drivers.end() ? LBName(it->second.name) : "KART " + std::to_string(r.num);
        unsigned long nc = r.state ? C_RED : r.pit ? C_CYAN : C_TXT;

        if (r.num == g_fastestNum && g_fastestNum != 0) {          // fastest lap tag, outside the left edge
            Rect(X - 28 * S, y, 26 * S, RH, C_LBFL);
            Text("FL", X - 15 * S, y + 7 * S, 15 * S, 1, C_TXT);
        }
        Rect(X, y, 28 * S, RH, C_LBPOS);
        Text(std::to_string(i + 1), X + 14 * S, y + 7 * S, 16 * S, 1, C_TXT);
        Rect(X + 28 * S, y, 40 * S, RH, C_LBAMBER);
        Text(std::to_string(r.num), X + 48 * S, y + 6 * S, 18 * S, 1, C_BLACK);
        Rect(X + 68 * S, y, W - 68 * S - GW, RH, (i & 1) ? C_LBN2 : C_LBN1);
        Text(name, X + 77 * S, y + 6 * S, 18 * S, 0, nc);

        bool title = false; std::string g; unsigned long gc = C_TXT;
        if (info) g = InfoText(g_kcMode, r, it != g_drivers.end() ? &it->second : nullptr);
        else if (i == 0) { g = g_kcMode == 0 ? "Interval" : "Gap"; title = true; }       // leader row shows the column title
        else if (r.state == 1) { g = "DNS"; gc = C_RED; } else if (r.state == 2) { g = "OUT"; gc = C_RED; } else if (r.state == 3) { g = "DSQ"; gc = C_RED; }
        else if (r.pit) { g = "PIT"; gc = C_CYAN; }
        else if (r.gapLaps > 0) g = "+" + std::to_string(r.gapLaps) + (r.gapLaps == 1 ? " Lap" : " Laps");
        else { int ms = g_kcMode == 0 ? r.gap - g_rows[i - 1].gap : r.gap; char b[24]; snprintf(b, sizeof b, "+%.2f", ms / 1000.0); g = b; }
        Rect(X + W - GW, y, GW, RH, title ? C_LBTITLE : C_LBGAP);
        Text(g, X + W - GW / 2, y + (info ? 9 : 7) * S, (info ? 14 : 17) * S, 1, gc);

        DWORD age = now - a.flashT;                                // overtake flash
        if (a.dir != 0 && age < 1500) {
            float f = 1.0f - (float)age / 1500.0f;
            Rect(X, y, W, RH, a.dir > 0 ? ABGR(60, 255, 130, (int)(150 * f)) : ABGR(214, 48, 49, (int)(110 * f)));
        }
    }
}

EXPORT void Draw(int, int *nQuads, void **quads, int *nStrings, void **strings) {
    g_nq = g_ns = 0;
    RECT rc; bool focused = GameFocused(&rc);
    if (focused && rc.bottom > 0) g_ar = (float)rc.right / (float)rc.bottom;
    PollKeys(focused);
    *quads = g_quads; *strings = g_strs;
    if (g_gridOn) { DrawGrid(); *nQuads = g_nq; *nStrings = g_ns; return; }
    if (!g_visible || g_rows.empty()) { *nQuads = 0; *nStrings = 0; return; }
    if (g_style == 4) { DrawLB(); *nQuads = g_nq; *nStrings = g_ns; return; }
    if (g_style == 3) { DrawKA(); *nQuads = g_nq; *nStrings = g_ns; return; }
    if (g_style == 2) { DrawKC(); *nQuads = g_nq; *nStrings = g_ns; return; }

    const float S = g_scale, W = 300 * S, RH = 21 * S, PITCH = 22 * S, X = g_x, Y = g_y;
    int rows = std::min<int>((int)g_rows.size(), g_maxRows);

    // ---- header: class + lap block, DIFF label, green bar ----
    std::string cls = g_sessionName;
    auto lead = g_drivers.find(g_rows[0].num);
    if (lead != g_drivers.end() && !lead->second.cat.empty()) cls = lead->second.cat;
    char lap[40];
    if (g_numLaps > 0) snprintf(lap, sizeof lap, "%d/%d", std::min(g_rows[0].laps + 1, g_numLaps), g_numLaps);
    else snprintf(lap, sizeof lap, "%s", FmtTime(g_sessionTime).c_str());
    float hx = X + 36 * S;
    Rect(hx, Y, 92 * S, 46 * S, C_NAVY);
    Text(cls, hx + 46 * S, Y + 3 * S, 17 * S, 1, C_LIME);
    Text(lap, hx + 46 * S, Y + 22 * S, 19 * S, 1, C_TXT);
    Rect(X + W - 54 * S, Y + 26 * S, 54 * S, 20 * S, C_NAVY);
    Text(g_interval ? "INT" : "DIFF", X + W - 27 * S, Y + 28 * S, 13 * S, 1, C_DIM);
    Rect(hx, Y + 46 * S, 92 * S, 6 * S, C_LIME);   // same length as the lap block

    // ---- rows (slide to new place, flash on overtake) ----
    DWORD now = GetTickCount();
    float dt = g_lastTick ? (now - g_lastTick) / 1000.0f : 0.016f;
    if (dt > 0.1f) dt = 0.1f;
    g_lastTick = now;
    const float k = std::min(1.0f, dt * 9.0f), top = Y + 56 * S;
    for (int i = 0; i < rows; i++) {
        const Row &r = g_rows[i];
        Anim &a = g_anim[r.num];
        if (a.prevIdx < 0) { a.y = (float)i; a.prevIdx = i; }
        else if (i != a.prevIdx) { a.dir = i < a.prevIdx ? 1 : -1; a.flashT = now; a.prevIdx = i; }
        a.y += ((float)i - a.y) * k;
        float y = top + a.y * PITCH;

        auto it = g_drivers.find(r.num);
        std::string name = it != g_drivers.end() ? it->second.name : "Kart " + std::to_string(r.num);
        if (name.size() > 20) name.resize(20);
        int start = (it != g_drivers.end() && it->second.startPos > 0) ? it->second.startPos : i + 1;
        int ch = start - (i + 1);   // + = places gained

        Rect(X, y, 34 * S, RH, ch > 0 ? C_UP : ch < 0 ? C_DN : C_EQ);
        if (ch == 0) Text("-", X + 17 * S, y + 2 * S, 14 * S, 1, C_TXT);
        else {
            Text(std::to_string(ch > 0 ? ch : -ch), X + 5 * S, y + 2 * S, 14 * S, 0, C_TXT);
            Tri(X + 23 * S, y + 7 * S, 8 * S, 7 * S, ch > 0, C_TXT);
        }
        Rect(X + 36 * S, y, 24 * S, RH, C_NAVY);
        Text(std::to_string(i + 1), X + 48 * S, y + 2 * S, 14 * S, 1, C_TXT);
        Rect(X + 62 * S, y, 42 * S, RH, C_YELLOW);                       // yellow number box, black number
        Text(std::to_string(r.num), X + 83 * S, y + 2 * S, 14 * S, 1, C_BLACK);
        unsigned long bg = (i & 1) ? C_BLUE2 : C_BLUE1;
        Rect(X + 106 * S, y, W - 106 * S, RH, bg);
        Text(name, X + 114 * S, y + 2 * S, 14 * S, 0, r.pit ? C_CYAN : C_TXT);

        std::string g; unsigned long gc = C_TXT;
        if (r.state == 1) { g = "DNS"; gc = C_RED; } else if (r.state == 2) { g = "OUT"; gc = C_RED; } else if (r.state == 3) { g = "DSQ"; gc = C_RED; }
        else if (r.pit) { g = "PIT"; gc = C_CYAN; }
        else if (i == 0) g = std::to_string(r.laps) + " Laps";
        else if (r.gapLaps > 0) g = "+" + std::to_string(r.gapLaps) + (r.gapLaps == 1 ? " Lap" : " Laps");
        else {
            int ms = g_interval ? r.gap - g_rows[i - 1].gap : r.gap;
            char b[24]; snprintf(b, sizeof b, "+%.3f", ms / 1000.0); g = b;
        }
        Text(g, X + W - 8 * S, y + 2 * S, 14 * S, 2, gc);

        // overtake flash: green for the kart that moved up, red for the one that lost the place
        DWORD age = now - a.flashT;
        if (a.dir != 0 && age < 1500) {
            float f = 1.0f - (float)age / 1500.0f;
            if (a.dir > 0) { Rect(X + 36 * S, y, W - 36 * S, RH, ABGR(60, 255, 130, (int)(170 * f))); Rect(X - 5 * S, y, 4 * S, RH, ABGR(60, 255, 130, (int)(255 * f))); }
            else Rect(X + 36 * S, y, W - 36 * S, RH, ABGR(214, 48, 49, (int)(130 * f)));
        }
    }

    // ---- footer: session name and track ----
    float fy = top + rows * PITCH + 2 * S, fx = X + 36 * S, fw = W - 36 * S;
    std::string trk = g_track.size() > 30 ? g_track.substr(0, 30) : g_track;
    Rect(fx, fy, fw, 3 * S, C_LIME);
    Rect(fx, fy + 3 * S, fw, 36 * S, C_NAVY);
    Text(g_sessionName, fx + fw / 2, fy + 6 * S, 15 * S, 1, C_TXT);
    Text(trk, fx + fw / 2, fy + 23 * S, 12 * S, 1, C_DIM);
    *nQuads = g_nq; *nStrings = g_ns;
}
