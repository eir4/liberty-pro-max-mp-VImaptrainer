// The VI HUD minimap (VIMinimap.asi), lifted as a module next to GTAIV.exe.
//
// On Windows the plugin hooks the game's radar draw function with MinHook
// and draws the minimap itself through the game's D3D9 device. There is no
// code to patch here: the radar function is replaced in the exe's manifest
// (replace 00D498A0 Radar) and the plugin's three MinHook entry points in
// viminimap.manifest, and the pieces meet below:
//
//   * MH_CreateHook records the plugin's detour and hands back the radar's
//     own address as the "trampoline", MH_EnableHook switches it on;
//   * Radar() calls the detour (once the plugin enabled it); the detour's
//     call to the "original" comes back here and runs the lifted radar.
//
// Without VIMinimap.asi (lift.sh lifts it only if it sits beside GTAIV.exe)
// Radar() is just the lifted function. Until the plugin has created and
// enabled its hook, which it does from a thread of its own once the game
// is up, the same holds.
//
// GTAIV_MINIMAP=0 turns it off.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <fstream>
#include <initializer_list>
#include <string>
#include <unordered_map>
#include <vector>

#include "hook_util.h"
#include "option.h"
#include "runtime/hle/hle.h"
#include "runtime/lifted.h"
#include <cstdio>

#include "runtime/log.h"
#include "runtime/runtime.h"
#include "script_natives.h"

// A log line that is on disk at once: a crash right after it must not lose it.
#define MM_LOG(...) do { ::recomp::WarnF(__VA_ARGS__); std::fflush(stderr); } while (0)

namespace recomp::gen {

void f_00D498A0_lifted(Ctx& c);

namespace {

constexpr gaddr kRadar = 0x00D498A0;

#ifdef GTAIV_MINIMAP_MODULE

constexpr int kMhOk = 0;
constexpr int kMhUnsupported = 8;  // MH_ERROR_UNSUPPORTED_FUNCTION

std::atomic<gaddr> g_detour{0};   // the plugin's detour for the radar
std::atomic<bool> g_enabled{false};
std::atomic<bool> g_load_started{false};

// Set while the detour runs on this thread: its call to the "original"
// (the radar's own address) is then the lifted radar, not the detour again.
thread_local bool t_in_detour = false;

uint32_t StackArg(const Ctx& c, int i) { return Rd32(c.esp + 4 + 4 * uint32_t(i)); }

// stdcall return: the result in eax, the return address and n arguments off.
void ReturnStd(Ctx& c, uint32_t v, int nargs) {
  c.eax = v;
  c.esp += 4 + 4 * uint32_t(nargs);
}

// The iPhone's HUD (GTAIV_PHONE_HUD=1, set by the launcher on an iPhone): the
// screen has rounded corners and a notch, so the map goes to the top, clear of
// them, and health and armour are two round gauges to its left (where the
// phone's own status icons sit) instead of the plugin's bars at the top left.
//
// The plugin reads its panel from VIMinimap/VIMinimap.ini, [Panel] X, Y,
// Width and Height in pixels of a 1920x1080 screen (scaled by the screen's
// height). Its UI commands (MM_UI) use a 720 high screen: this is a picture
// of those, 1 unit = 1/720 of the screen's height.
bool g_phone_hud = false;
constexpr int kPhonePanelX = 200, kPhonePanelY = 50, kPhonePanelW = 302, kPhonePanelH = 168;
constexpr float kGaugeD = 50.f, kGaugeX = 92.f, kGaugeY0 = 58.f, kGaugeStep = 58.f;

// Sets the keys of the ini's [Panel] section (the rest of each line, its comment, stays).
void SetPanelLayout() {
  const char* dir = std::getenv("GTAIV_GAME_DIR");
  if (!dir || !*dir) return;
  const std::string path = std::string(dir) + "/VIMinimap/VIMinimap.ini";
  std::ifstream in(path);
  if (!in) {
    MM_LOG("minimap: phone layout: %s is missing\n", path.c_str());
    return;
  }
  std::vector<std::string> lines;
  for (std::string l; std::getline(in, l);) lines.push_back(l);
  in.close();
  const struct { const char* key; int value; } kKeys[] = {
      {"X", kPhonePanelX}, {"Y", kPhonePanelY}, {"Width", kPhonePanelW}, {"Height", kPhonePanelH}};
  bool panel = false, changed = false;
  for (std::string& l : lines) {
    const size_t a = l.find_first_not_of(" \t");
    if (a == std::string::npos) continue;
    if (l[a] == '[') {
      panel = l.compare(a, 7, "[Panel]") == 0;
      continue;
    }
    if (!panel) continue;
    const size_t eq = l.find('=');
    if (eq == std::string::npos) continue;
    size_t k1 = l.find_last_not_of(" \t", eq - 1);
    const std::string key = k1 == std::string::npos ? "" : l.substr(a, k1 - a + 1);
    for (const auto& k : kKeys) {
      if (key != k.key) continue;
      const size_t rest = l.find(';', eq);
      std::string now = l.substr(0, eq + 1) + " " + std::to_string(k.value);
      if (rest != std::string::npos) now += std::string(rest > now.size() ? rest - now.size() : 1, ' ') + l.substr(rest);
      if (now != l) { l = now; changed = true; }
    }
  }
  if (!changed) return;
  std::ofstream out(path, std::ios::trunc);
  for (const std::string& l : lines) out << l << "\n";
  MM_LOG("minimap: phone layout written to %s\n", path.c_str());
}

// One round gauge: a dark disc, a ring of dots lit clockwise from the top up
// to `value`, and the icon in the middle (a cross for health, a shield for armour).
void AddGauge(std::string& s, float cx, float cy, float value, int lit, const int rgb[3], bool shield) {
  char b[160];
  auto P = [&](float x, float y, float w, float h, int r, int g, int bl, float a, float rad) {
    std::snprintf(b, sizeof b, "P %.1f %.1f %.1f %.1f %d %d %d %.2f %.1f\n", x, y, w, h, r, g, bl, a, rad);
    s += b;
  };
  (void)value;
  P(cx - kGaugeD / 2, cy - kGaugeD / 2, kGaugeD, kGaugeD, 8, 9, 12, 0.62f, kGaugeD / 2);
  constexpr int kDots = 20;
  const float ring = kGaugeD / 2 - 4.5f, dot = 4.f;
  for (int i = 0; i < kDots; i++) {
    const float th = (-90.f + 360.f * float(i) / kDots) * 3.14159265f / 180.f;
    const bool on = i < lit;
    P(cx + ring * std::cos(th) - dot / 2, cy + ring * std::sin(th) - dot / 2, dot, dot, on ? rgb[0] : 255, on ? rgb[1] : 255,
      on ? rgb[2] : 255, on ? 0.95f : 0.16f, dot / 2);
  }
  if (!shield) {  // a cross
    P(cx - 1.8f, cy - 7.f, 3.6f, 14.f, 255, 255, 255, 1.f, 1.f);
    P(cx - 7.f, cy - 1.8f, 14.f, 3.6f, 255, 255, 255, 1.f, 1.f);
  } else {  // a shield, in rows
    P(cx - 6.5f, cy - 7.5f, 13.f, 3.f, 255, 255, 255, 1.f, 1.f);
    P(cx - 6.5f, cy - 4.5f, 13.f, 4.f, 255, 255, 255, 1.f, 1.f);
    P(cx - 5.5f, cy - 0.5f, 11.f, 3.f, 255, 255, 255, 1.f, 1.f);
    P(cx - 3.5f, cy + 2.5f, 7.f, 3.f, 255, 255, 255, 1.f, 1.f);
    P(cx - 1.5f, cy + 5.5f, 3.f, 2.f, 255, 255, 255, 1.f, 1.f);
  }
}

// Loads the plugin the first time the radar is drawn (the game is up by
// then): LoadLibraryA runs its DllMain, which starts its thread.
void LoadPlugin(Ctx& c) {
  if (g_load_started.exchange(true)) return;
  hook::KeepRegs keep(c);
  const gaddr alloc = hle::ThunkFor("kernel32.dll", "VirtualAlloc");
  const gaddr load = hle::ThunkFor("kernel32.dll", "LoadLibraryA");
  const gaddr name = gaddr(CallGuest(c, alloc, {0, 0x1000, 0x3000, 4}));
  if (!name) {
    MM_LOG("minimap: no memory for the plugin's name\n");
    return;
  }
  static const char kName[] = "VIMinimap.asi";
  for (size_t i = 0; i < sizeof kName; i++) Wr8(name + gaddr(i), uint8_t(kName[i]));
  if (OptionOn("GTAIV_PHONE_HUD", false)) {
    g_phone_hud = true;
    SetPanelLayout();  // before the plugin reads its ini
  }
  MM_LOG("minimap: loading VIMinimap.asi%s\n", g_phone_hud ? " (phone layout)" : "");
  if (!CallGuest(c, load, {name})) MM_LOG("minimap: VIMinimap.asi did not load\n");
  else MM_LOG("minimap: VIMinimap.asi loaded; waiting for its hook\n");
}


// What VIMinimap.cs feeds the plugin each frame (struct MMFrame there, Pack 4).
struct MMFrame {
  float x, y, z, cam_heading, ped_heading, speed, air;
  int32_t flags;
  float hour, health, armour, stamina, tx, ty, tz;
  int32_t target_kind, bars;
  float zoom_mul, r0, r1, r2, r3, r4, r5;
};
static_assert(sizeof(MMFrame) == 96, "MMFrame is what the plugin reads");

enum : uint32_t {  // the game's script commands (hashes as in FusionFix's natives table)
  N_GET_PLAYER_ID = 0x62E319C6,
  N_CONVERT_INT_TO_PLAYERINDEX = 0x5996315E,
  N_GET_PLAYER_CHAR = 0x511454A9,
  N_GET_CHAR_COORDINATES = 0x2B5C06E6,
  N_GET_CHAR_HEADING = 0x057A3AC7,
  N_IS_CHAR_IN_ANY_CAR = 0x71184DA3,
  N_GET_CAR_CHAR_IS_USING = 0x1B067237,
  N_GET_CAR_SPEED = 0x16DD2D00,
  N_GET_TIME_OF_DAY = 0x384B3876,
  N_GET_CHAR_SPEED = 0x3E156AFC,
  N_GET_CHAR_HEALTH = 0x4B6C2256,
  N_GET_CHAR_ARMOUR = 0x3C756E54,
  N_STORE_WANTED_LEVEL = 0x12AA6D71,
  N_GET_GAME_CAM = 0x0B2A2801,
  N_GET_ROOT_CAM = 0x75E005F1,
  N_DOES_CAM_EXIST = 0x46953225,
  N_GET_CAM_ROT = 0x51A06698,
  N_GET_ENGINE_HEALTH = 0x2B0A05E0,
  N_GET_CAR_MODEL = 0x5FF84497,
  N_IS_THIS_MODEL_A_HELI = 0x62EA75E0,
  N_IS_THIS_MODEL_A_PLANE = 0x176F4D4C,
  N_GET_GROUND_Z_FOR_3D_COORD = 0x6D902EE3,
  N_GET_DISPLAY_NAME_FROM_VEHICLE_MODEL = 0x404E0056,
  N_GET_STRING_FROM_TEXT_FILE = 0x332F0E9A,
  N_GET_FIRST_BLIP_INFO_ID = 0x3BD729E9,
  N_GET_NEXT_BLIP_INFO_ID = 0x154932F0,
  N_DOES_BLIP_EXIST = 0x590A6FF4,
  N_GET_BLIP_SPRITE = 0x30B1316B,
  N_GET_BLIP_COLOUR = 0x59B425DA,
  N_GET_BLIP_INFO_ID_TYPE = 0x6A9E5CE5,
  N_GET_BLIP_INFO_ID_PED_INDEX = 0x5FD47B45,
  N_GET_BLIP_INFO_ID_CAR_INDEX = 0x566D04C2,
  N_GET_BLIP_COORDS = 0x4C1E75DB,
  N_GET_DRIVER_OF_CAR = 0x22457083,
  N_GET_PED_TYPE = 0x18F477E1,
  N_DOES_CHAR_EXIST = 0x46531797,
  N_IS_CHAR_DEAD = 0x6A6B4F18,
  N_DOES_VEHICLE_EXIST = 0x67A42263,
  N_IS_CAR_DEAD = 0x2AAB340A,
};

float AsFloat(uint32_t u) {
  float f;
  std::memcpy(&f, &u, 4);
  return f;
}

// One script command by hash (the handler is looked up once).
uint32_t Cmd(Ctx& c, uint32_t base, uint32_t hash, std::initializer_list<uint32_t> args) {
  static std::unordered_map<uint32_t, gaddr> handlers;
  auto it = handlers.find(hash);
  if (it == handlers.end()) it = handlers.emplace(hash, natives::Find(c, hash)).first;
  return it->second ? natives::Call(c, base, it->second, args) : 0;
}

std::atomic<gaddr> g_mm_frame{0};

float Clamp01(float v) { return v < 0.f ? 0.f : v > 1.f ? 1.f : v; }
uint32_t Bits(float f) {
  uint32_t u;
  std::memcpy(&u, &f, 4);
  return u;
}
double NowSeconds() {
  using namespace std::chrono;
  return duration<double>(steady_clock::now().time_since_epoch()).count();
}

// What VIMinimap.cs did with ScriptHook, with the game's own commands:
// the blips (a scan of every sprite's list in slices, then a refresh ten
// times a second), police, the route target, the health and armour bars, the
// camera's heading, the vehicle's name and the wanted tint.
struct KnownBlip {
  uint32_t h = 0, ent = 0;
  int sprite = 0, colour = 0, rgb = 0, kind = 0;  // kind: 2 vehicle, 4 person
  bool edge = false, objective = false, police = false;
};

struct MinimapState {
  std::vector<KnownBlip> known, scan;
  std::vector<float> blips;
  int scan_at = -1, blip_count = 0, target_kind = 0, car_named = 0, car_checked = 0;
  uint32_t waypoint = 0, scan_wp = 0;
  float tx = 0, ty = 0, tz = 0, engine = -1.f;
  bool cops_around = false, air_car = false, sprite_ok = true;
  double next_scan = 0, next_blips = 0, next_clock = 0, wanted_since = -1;
  float hour = 0;
  std::vector<int> hud;
  bool bars_on = true, route_on = true;
  bool init = false;
  gaddr mm_blips = 0, mm_want = 0, mm_text = 0, mm_ui = 0;
  bool phone_hud = false;  // an iPhone: the map at the top, health and armour as circles
  int ui_lit_h = -1, ui_lit_a = -1;
  std::string ui_cmds;
  int logged_seen = 0;
};
MinimapState g_ms;

// IV's colour palette (common/data/hudColor.dat, the [HD] list): what a blip's
// colour index means.
int HudRgb(int i) {
  auto& hud = g_ms.hud;
  if (hud.empty()) {
    const char* dir = std::getenv("GTAIV_GAME_DIR");
    std::ifstream in(std::string(dir ? dir : ".") + "/common/data/hudColor.dat");
    std::string line;
    bool hd = false;
    while (in && std::getline(in, line)) {
      size_t a = line.find_first_not_of(" \t\r");
      if (a == std::string::npos || line[a] == '#') continue;
      if (line[a] == '[') {
        if (hd) break;
        hd = line.compare(a, 4, "[HD]") == 0;
        continue;
      }
      if (!hd) continue;
      char name[64];
      int r, g, b;
      if (std::sscanf(line.c_str() + a, "%63s %d %d %d", name, &r, &g, &b) == 4) hud.push_back((r << 16) | (g << 8) | b);
    }
    if (hud.size() < 32) hud = {0xFFFFFF, 0xE1E1E1, 0, 0x646464, 0x994545};
    MM_LOG("minimap: hudColor.dat: %u colours\n", unsigned(hud.size()));
  }
  return i >= 0 && size_t(i) < hud.size() ? hud[size_t(i)] : 0xE1E1E1;
}

constexpr int kPerson[] = {23, 25, 26, 27, 28, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 53, 55, 63, 64, 69, 74, 76, 80, 93};
// shop-type places stay off the minimap (the pause map keeps them), and the police chase
constexpr int kHidden[] = {21, 22, 47, 50, 57, 59, 75, 82, 83, 84, 86, 91, 68};
template <size_t N>
bool In(const int (&a)[N], int v) {
  for (int x : a)
    if (x == v) return true;
  return false;
}

struct Native {
  Ctx& c;
  uint32_t base;
  uint32_t Out(int i) const { return base + natives::kOut + 4u * uint32_t(i); }
  uint32_t operator()(uint32_t hash, std::initializer_list<uint32_t> a) { return Cmd(c, base, hash, a); }
  // a command that writes a value through its last argument
  uint32_t Ref(uint32_t hash, std::initializer_list<uint32_t> a, int slot = 0) {
    Wr32(Out(slot), 0);
    Cmd(c, base, hash, a);
    return Rd32(Out(slot));
  }
};

// Where a blip is: the handler writes the vector into its own context.
bool BlipPos(Native& n, uint32_t b, float& x, float& y, float& z) {
  Wr32(n.base + 0x20, 0);
  Wr32(n.base + 0x24, 0);
  Wr32(n.base + 0x28, 0);
  const uint32_t vec = n.Out(4);
  Wr32(vec, 0);
  Wr32(vec + 4, 0);
  Wr32(vec + 8, 0);
  n(N_GET_BLIP_COORDS, {b, vec});
  x = AsFloat(Rd32(n.base + 0x20));
  y = AsFloat(Rd32(n.base + 0x24));
  z = AsFloat(Rd32(n.base + 0x28));
  if (x == 0.f && y == 0.f) {  // some builds write through the pointer
    x = AsFloat(Rd32(vec));
    y = AsFloat(Rd32(vec + 4));
    z = AsFloat(Rd32(vec + 8));
  }
  return !(x == 0.f && y == 0.f);
}

bool IsPolice(Native& n, uint32_t b, int btype, uint32_t& ent) {
  ent = 0;
  uint32_t ped = 0;
  if (btype == 2) {
    ped = n(N_GET_BLIP_INFO_ID_PED_INDEX, {b});
    ent = ped;
  } else {
    const uint32_t car = n(N_GET_BLIP_INFO_ID_CAR_INDEX, {b});
    ent = car;
    if (car) ped = n.Ref(N_GET_DRIVER_OF_CAR, {car, n.Out(0)});
  }
  return ped != 0 && n.Ref(N_GET_PED_TYPE, {ped, n.Out(0)}) == 6;
}

// still worth drawing: the ped / car exists, is alive, and (police) still has a cop in it
bool StillThere(Native& n, const KnownBlip& k) {
  if (k.kind == 4) return (n(N_DOES_CHAR_EXIST, {k.ent}) & 0xFF) && !(n(N_IS_CHAR_DEAD, {k.ent}) & 0xFF);
  if (!(n(N_DOES_VEHICLE_EXIST, {k.ent}) & 0xFF) || (n(N_IS_CAR_DEAD, {k.ent}) & 0xFF)) return false;
  if (k.police) {
    const uint32_t d = n.Ref(N_GET_DRIVER_OF_CAR, {k.ent, n.Out(0)});
    return d != 0 && n.Ref(N_GET_PED_TYPE, {d, n.Out(0)}) == 6;
  }
  return true;
}

void ScanStep(Native& n, double now, float mx, float my, float mz) {
  MinimapState& m = g_ms;
  const int end = std::min(95, m.scan_at + 24);
  for (int sp = m.scan_at; sp < end; sp++) {
    if (sp == 6 || sp == 7) continue;
    uint32_t b = n(N_GET_FIRST_BLIP_INFO_ID, {uint32_t(sp)});
    for (int guard = 0; guard < 700 && b != 0; guard++) {
      if (!(n(N_DOES_BLIP_EXIST, {b}) & 0xFF)) break;
      const int real = m.sprite_ok ? int(n(N_GET_BLIP_SPRITE, {b})) : sp;
      const int col = int(n.Ref(N_GET_BLIP_COLOUR, {b, n.Out(0)}));
      const int btype = int(n(N_GET_BLIP_INFO_ID_TYPE, {b}));
      const bool skip = In(kHidden, real);
      bool cop = false;
      uint32_t ent = 0;
      if (!skip && (btype == 1 || btype == 2)) cop = IsPolice(n, b, btype, ent);
      if (m.logged_seen < 60) {
        m.logged_seen++;
        MM_LOG("minimap: blip seen: list %d sprite %d colour %d type %d%s\n", sp, real, col, btype, cop ? " POLICE" : "");
      }
      if (sp == 8) {
        m.scan_wp = b;
      } else if (!skip) {
        KnownBlip k;
        k.h = b;
        k.sprite = real;
        k.colour = col;
        k.rgb = HudRgb(col);
        k.edge = real <= 8 || In(kPerson, real);
        k.objective = real <= 5 && col == 5;
        k.kind = btype == 1 ? 2 : btype == 2 ? 4 : 0;
        k.police = cop;
        k.ent = ent;
        if (cop) k.edge = true;
        m.scan.push_back(k);
      }
      b = n(N_GET_NEXT_BLIP_INFO_ID, {uint32_t(sp)});
    }
  }
  m.scan_at = end;
  if (m.scan_at >= 95) {
    m.scan_at = -1;
    m.known = m.scan;
    m.cops_around = std::any_of(m.known.begin(), m.known.end(), [](const KnownBlip& k) { return k.police; });
    m.waypoint = m.scan_wp;
    (void)now;
    (void)mx;
    (void)my;
    (void)mz;
  }
}

void RefreshBlips(Native& n, float mx, float my, float mz, uint32_t out_array) {
  MinimapState& m = g_ms;
  struct E { float v[8]; float d; };
  std::vector<E> t0, t1, t2;
  std::unordered_map<int, bool> cop_cells;
  float best = 1e9f, px = 0, py = 0, pz = 0;
  int mkind = 0;
  constexpr float kPickupRange = 130.f;
  for (const KnownBlip& k : m.known) {
    float x, y, z;
    if (!BlipPos(n, k.h, x, y, z)) continue;
    if (k.kind != 0 && k.ent != 0 && !StillThere(n, k)) continue;
    int s2 = k.sprite;
    if (k.sprite <= 3) {
      const float dz = z - mz;
      if (dz > 4.f) s2 = 4;
      else if (dz < -4.f) s2 = 5;
    }
    const float d = (x - mx) * (x - mx) + (y - my) * (y - my);
    if (k.objective && d < best) { best = d; px = x; py = y; pz = z; mkind = 2; }
    const bool pickup = k.sprite <= 8 && !k.objective && k.kind == 0 && !k.police && k.colour != 1 && k.colour != 5;
    int rgb = k.rgb;
    float scale = 1.f;
    if (k.police) {
      rgb = 0x6E9BE8;
      scale = k.kind == 2 ? 1.8f : 1.3f;
      if (k.kind == 4 && (n(N_IS_CHAR_IN_ANY_CAR, {k.ent}) & 0xFF)) scale = 1.8f;
      if (d < 9.f) continue;  // never a cop blip on yourself
      const int cell = int(x / 3.f) * 100003 + int(y / 3.f);  // a cop and his car are one blip
      if (cop_cells.count(cell)) continue;
      cop_cells[cell] = true;
    }
    const bool edge = k.edge && !pickup;
    if (!edge && d > (pickup ? kPickupRange * kPickupRange : 500.f * 500.f)) continue;
    E e;
    e.v[0] = x; e.v[1] = y; e.v[2] = z; e.v[3] = float(s2);
    std::memcpy(&e.v[4], &rgb, 4);
    const int kd = (edge ? 1 : 0) | k.kind;
    e.v[5] = float(kd);
    e.v[6] = scale; e.v[7] = 0.f; e.d = d;
    (pickup ? t2 : (k.objective || k.kind != 0 || k.police || k.edge) ? t0 : t1).push_back(e);
  }
  auto by_d = [](const E& a, const E& b) { return a.d < b.d; };
  std::sort(t0.begin(), t0.end(), by_d);
  std::sort(t1.begin(), t1.end(), by_d);
  std::sort(t2.begin(), t2.end(), by_d);
  constexpr size_t kCap = 500;
  std::vector<E> all;
  for (auto* t : {&t0, &t1, &t2})
    for (const E& e : *t)
      if (all.size() < kCap) all.push_back(e);
  // the plugin reads rgb as an int, the kind/edge word as a float
  uint32_t* dst = reinterpret_cast<uint32_t*>(GPtr(out_array));
  for (size_t i = 0; i < all.size(); i++)
    for (int j = 0; j < 8; j++) {
      uint32_t u;
      std::memcpy(&u, &all[i].v[j], 4);
      dst[i * 8 + size_t(j)] = u;
    }
  m.blip_count = int(all.size());
  float wx, wy, wz;
  if (m.waypoint != 0 && BlipPos(n, m.waypoint, wx, wy, wz)) {
    m.target_kind = 1; m.tx = wx; m.ty = wy; m.tz = wz;
  } else if (mkind != 0) {
    m.target_kind = mkind; m.tx = px; m.ty = py; m.tz = pz;
  } else {
    m.target_kind = 0;
  }
}

std::string GuestString(gaddr p, size_t max = 40) {
  std::string s;
  if (!p) return s;
  for (size_t i = 0; i < max; i++) {
    const char ch = char(Rd8(p + gaddr(i)));
    if (!ch) break;
    s.push_back(ch);
  }
  return s;
}

void FeedPlugin(Ctx& c) {
  MinimapState& m = g_ms;
  if (!g_mm_frame.load()) {
    const gaddr f = BindImport("VIMinimap.asi", "MM_Frame");
    if (!f) return;
    g_mm_frame.store(f);
    m.mm_blips = BindImport("VIMinimap.asi", "MM_Blips");
    m.mm_want = BindImport("VIMinimap.asi", "MM_Want");
    m.mm_text = BindImport("VIMinimap.asi", "MM_Text");
    m.mm_ui = BindImport("VIMinimap.asi", "MM_UI");
    m.phone_hud = g_phone_hud;
    m.bars_on = OptionOn("GTAIV_MINIMAP_BARS", true);
    m.route_on = OptionOn("GTAIV_MINIMAP_ROUTE", true);
    MM_LOG("minimap: MM_Frame %08X, MM_Blips %08X, MM_Want %08X, MM_Text %08X\n", unsigned(f), unsigned(m.mm_blips),
           unsigned(m.mm_want), unsigned(m.mm_text));
  }
  hook::KeepRegs keep(c);
  const uint32_t esp0 = c.esp;
  constexpr uint32_t kBlipBytes = 500 * 32, kTextBytes = 128, kUiBytes = 6144;
  c.esp -= natives::kSize + sizeof(MMFrame) + kTextBytes + kBlipBytes + kUiBytes + 0x40;
  const uint32_t base = uint32_t(c.esp) & ~0xFu;
  c.esp = base;
  const uint32_t frame = base + natives::kSize;
  const uint32_t text = frame + sizeof(MMFrame) + 0x10;
  const uint32_t blips = text + kTextBytes;
  const uint32_t ui = blips + kBlipBytes;
  std::memset(GPtr(frame), 0, sizeof(MMFrame));
  Native n{c, base};
  MMFrame f{};
  f.r0 = -1.f;
  f.zoom_mul = 1.f;
  f.stamina = -1.f;
  const double now = NowSeconds();
  uint32_t player = 0;
  if (CallGuest(c, natives::kFindPlayerPed, {}) != 0) {
    player = n(N_CONVERT_INT_TO_PLAYERINDEX, {n(N_GET_PLAYER_ID, {})});
    const uint32_t ped = n.Ref(N_GET_PLAYER_CHAR, {player, n.Out(0)});
    if (ped != 0) {
      const uint32_t o = n.Out(0);
      n(N_GET_CHAR_COORDINATES, {ped, o, o + 4, o + 8});
      f.x = AsFloat(Rd32(o)); f.y = AsFloat(Rd32(o + 4)); f.z = AsFloat(Rd32(o + 8));
      f.ped_heading = AsFloat(n.Ref(N_GET_CHAR_HEADING, {ped, o}));
      f.cam_heading = f.ped_heading;
      {  // the game camera's heading (its z rotation)
        uint32_t cam = n.Ref(N_GET_GAME_CAM, {o});
        if (!cam || !(n(N_DOES_CAM_EXIST, {cam}) & 0xFF)) cam = n.Ref(N_GET_ROOT_CAM, {o});
        if (cam && (n(N_DOES_CAM_EXIST, {cam}) & 0xFF)) {
          n(N_GET_CAM_ROT, {cam, o, o + 4, o + 8});
          f.cam_heading = AsFloat(Rd32(o + 8));
        }
      }
      const bool in_car = (n(N_IS_CHAR_IN_ANY_CAR, {ped}) & 0xFF) != 0;
      f.flags = 1 | 128 | (in_car ? 2 : 0);
      uint32_t car = 0;
      if (in_car) car = n.Ref(N_GET_CAR_CHAR_IS_USING, {ped, o});
      if (car != 0) {
        f.speed = AsFloat(n.Ref(N_GET_CAR_SPEED, {car, o}));
        m.engine = Clamp01(AsFloat(n(N_GET_ENGINE_HEALTH, {car})) / 1000.f);
        f.r0 = m.engine;
        if (int(car) != m.car_named) {  // its name, once
          m.car_named = int(car);
          const uint32_t model = n.Ref(N_GET_CAR_MODEL, {car, o});
          const uint32_t label = n(N_GET_DISPLAY_NAME_FROM_VEHICLE_MODEL, {model});
          std::string key = GuestString(label);
          const uint32_t str = key.empty() ? 0 : n(N_GET_STRING_FROM_TEXT_FILE, {label});
          std::string name = str ? GuestString(str, 60) : key;
          for (size_t i = 0; i < kTextBytes; i++) Wr8(text + uint32_t(i), i < name.size() && i + 1 < kTextBytes ? uint8_t(name[i]) : 0);
          if (m.mm_text) CallGuest(c, m.mm_text, {0u, text});
          m.car_checked = 0;
        }
        if (m.car_checked != int(car)) {
          m.car_checked = int(car);
          const uint32_t model = n.Ref(N_GET_CAR_MODEL, {car, o});
          m.air_car = (n(N_IS_THIS_MODEL_A_HELI, {model}) & 0xFF) || (n(N_IS_THIS_MODEL_A_PLANE, {model}) & 0xFF);
        }
        if (m.air_car) {
          f.flags |= 4;
          const float gz = AsFloat(n.Ref(N_GET_GROUND_Z_FOR_3D_COORD, {Bits(f.x), Bits(f.y), Bits(f.z), o}));
          f.air = std::max(0.f, f.z - (gz > -100.f ? gz : f.z));
        }
      } else {
        f.speed = AsFloat(n.Ref(N_GET_CHAR_SPEED, {ped, o}));
        if (f.speed > 5.2f) f.flags |= 8;  // sprinting: the stamina rings
      }
      if (now >= m.next_clock) {
        m.next_clock = now + 0.5;
        n(N_GET_TIME_OF_DAY, {o, o + 4});
        m.hour = float(int32_t(Rd32(o))) + float(int32_t(Rd32(o + 4))) / 60.f;
      }
      f.hour = m.hour;
      if (m.bars_on) {
        const int hp = int(n.Ref(N_GET_CHAR_HEALTH, {ped, o}));
        const int ar = int(n.Ref(N_GET_CHAR_ARMOUR, {ped, o}));
        f.health = Clamp01(float(hp - 100) / 100.f);
        f.armour = Clamp01(float(ar) / 100.f);
        f.bars = 1;
        if (m.phone_hud && m.mm_ui) {
          // two round gauges beside the map instead of the plugin's bars
          f.bars = 0;
          const int lh = int(std::lround(f.health * 20.f)), la = int(std::lround(f.armour * 20.f));
          if (lh != m.ui_lit_h || la != m.ui_lit_a || m.ui_cmds.empty()) {
            m.ui_lit_h = lh;
            m.ui_lit_a = la;
            static constexpr int kGreen[3] = {110, 205, 95}, kBlue[3] = {95, 155, 235};
            m.ui_cmds.clear();
            AddGauge(m.ui_cmds, kGaugeX, kGaugeY0, f.health, lh, kGreen, false);
            AddGauge(m.ui_cmds, kGaugeX, kGaugeY0 + kGaugeStep, f.armour, la, kBlue, true);
            if (m.ui_cmds.size() + 1 > kUiBytes) m.ui_cmds.clear();
          }
          for (size_t i = 0; i <= m.ui_cmds.size(); i++) Wr8(ui + uint32_t(i), i < m.ui_cmds.size() ? uint8_t(m.ui_cmds[i]) : 0);
          CallGuest(c, m.mm_ui, {5u, ui});
        }
      }
      // the blips: a scan in slices, then a refresh ten times a second
      if (m.scan_at < 0 && now >= m.next_scan) {
        m.next_scan = now + (m.cops_around ? 0.3 : 0.6);
        m.scan_at = 0;
        m.scan.clear();
        m.scan_wp = 0;
      }
      if (m.scan_at >= 0) {
        ScanStep(n, now, f.x, f.y, f.z);
        if (m.scan_at < 0) m.next_blips = 0;
      } else if (now >= m.next_blips) {
        m.next_blips = now + 0.1;
        RefreshBlips(n, f.x, f.y, f.z, blips);
        if (m.mm_blips) CallGuest(c, m.mm_blips, {blips, uint32_t(m.blip_count)});
      }
      f.target_kind = m.route_on ? m.target_kind : 0;
      f.tx = m.tx; f.ty = m.ty; f.tz = m.tz;
      // the wanted tint: blue as the police are told, then red and blue a second each
      const int w = int(n.Ref(N_STORE_WANTED_LEVEL, {player, o}));
      if (m.mm_want) {
        if (w <= 0) {
          m.wanted_since = -1;
          CallGuest(c, m.mm_want, {0u, 0u, 0u, 0u});
        } else {
          if (m.wanted_since < 0) m.wanted_since = now;
          const double t = now - m.wanted_since;
          const bool chase = t >= 5.0, red = chase && (int((t - 5.0) / 1.0) % 2) == 0;
          if (red) CallGuest(c, m.mm_want, {Bits(169.f), Bits(47.f), Bits(56.f), Bits(2.f)});
          else CallGuest(c, m.mm_want, {Bits(21.f), Bits(86.f), Bits(200.f), Bits(chase ? 2.f : 1.f)});
        }
      }
    }
  }
  std::memcpy(GPtr(frame), &f, sizeof f);
  static std::atomic<bool> first{false};
  if (!first.exchange(true))
    MM_LOG("minimap: first frame fed: at %.1f,%.1f,%.1f heading %.0f, flags %d, %.2f h\n", f.x, f.y, f.z, f.ped_heading,
           f.flags, f.hour);
  static int logged = 0;
  if (m.blip_count > 0 && logged < 3) {
    logged++;
    MM_LOG("minimap: %d blips fed (target kind %d)\n", m.blip_count, m.target_kind);
  }
  CallGuest(c, g_mm_frame.load(), {frame});
  c.esp = esp0;
}
#endif  // GTAIV_MINIMAP_MODULE

}  // namespace

#ifdef GTAIV_MINIMAP_MODULE

// MinHook: MH_STATUS MH_Initialize(void)
void f_10025AE0(Ctx& c) { ReturnStd(c, kMhOk, 0); }

// MH_STATUS MH_CreateHook(void* target, void* detour, void** original)
void f_100258A0(Ctx& c) {
  const gaddr target = StackArg(c, 0), detour = StackArg(c, 1), original = StackArg(c, 2);
  if (target != kRadar) {
    MM_LOG("minimap: the plugin hooks %08X, only the radar (%08X) is supported\n",
          unsigned(target), unsigned(kRadar));
    ReturnStd(c, kMhUnsupported, 3);
    return;
  }
  if (original) Wr32(original, kRadar);  // the "trampoline": the radar itself
  g_detour.store(detour);
  MM_LOG("minimap: the plugin hooked the radar (detour %08X)\n", unsigned(detour));
  ReturnStd(c, kMhOk, 3);
}

// MH_STATUS MH_EnableHook(void* target); NULL (MH_ALL_HOOKS) or the radar.
void f_10025AC0(Ctx& c) {
  const gaddr target = StackArg(c, 0);
  if ((target == 0 || target == kRadar) && g_detour.load()) {
    g_enabled.store(true);
    MM_LOG("minimap: the plugin's hook is on\n");
  }
  ReturnStd(c, kMhOk, 1);
}

// Diagnostics (manifest/viminimap.manifest): the C runtime's thread start,
// instruction by instruction, with the registers logged first.
void hook_10036858(Ctx& c) {  // mov edi, [ebp+8]
  MM_LOG("minimap: thread start: ebp %08X esp %08X eax %08X edi %08X\n", unsigned(c.ebp),
         unsigned(c.esp), unsigned(c.eax), unsigned(c.edi));
  c.edi = Rd32(c.ebp + 8);
  MM_LOG("minimap: thread start: the parameter is %08X\n", unsigned(c.edi));
}
void hook_10036871(Ctx& c) {  // mov [eax+0x360], edi
  MM_LOG("minimap: thread start: thread data at %08X, param %08X, esp %08X\n", unsigned(c.eax),
         unsigned(c.edi), unsigned(c.esp));
  Wr32(c.eax + 0x360, c.edi);
}
void hook_1003688E(Ctx& c) {  // mov [edi+0x10], al
  MM_LOG("minimap: thread start: storing at %08X\n", unsigned(c.edi + 0x10));
  Wr8(c.edi + 0x10, uint8_t(c.eax));
}
void hook_10036895(Ctx& c) {  // mov esi, [edi]
  MM_LOG("minimap: thread start: routine from [%08X], ebp %08X esp %08X\n", unsigned(c.edi),
         unsigned(c.ebp), unsigned(c.esp));
  c.esi = Rd32(c.edi);
}
void hook_10036897(Ctx& c) {  // push [edi+4]
  MM_LOG("minimap: thread start: routine %08X, its argument from [%08X]\n", unsigned(c.esi),
         unsigned(c.edi + 4));
  const uint32_t v = Rd32(c.edi + 4);
  c.esp -= 4;
  Wr32(c.esp, v);
}

#endif  // GTAIV_MINIMAP_MODULE

// The radar draw, void __cdecl(void).
void f_00D498A0(Ctx& c) {
#ifdef GTAIV_MINIMAP_MODULE
  static std::atomic<bool> first_draw{false};
  if (!first_draw.exchange(true)) MM_LOG("minimap: the radar is drawn for the first time\n");
  static std::atomic<uint32_t> draws{0};
  const uint32_t nth = ++draws;
  if (nth == 2 || nth == 100 || nth == 1000 || nth % 20000 == 0)
    MM_LOG("minimap: radar draw #%u (hook %s, in plugin %s)\n", nth, g_enabled.load() ? "on" : "off", t_in_detour ? "yes" : "no");
  if (nth == 2) {
    // Where the game's data is: the device global at its usual address and
    // at the plugin's (the game may sit lower on a phone), and the
    // plugin's view of the screen (its "drew:" line) against the game's.
    uint32_t a1 = 0, a2 = 0;
    try { a1 = Rd32(0x01745630); a2 = Rd32(0x015C5630); } catch (...) {}
    MM_LOG("minimap: device global 01745630 holds %08X, 015C5630 holds %08X\n", a1, a2);
  }
  if (OptionOn("GTAIV_MINIMAP", true)) {
    if (!t_in_detour) {
      if (g_enabled.load()) {
        static std::atomic<bool> first_detour{false};
        const bool log_it = !first_detour.exchange(true);
        if (log_it) MM_LOG("minimap: calling the plugin's radar detour %08X\n", uint32_t(g_detour.load()));
        FeedPlugin(c);
        t_in_detour = true;
        {
          hook::KeepRegs keep(c);
          CallGuest(c, g_detour.load(), {});
        }
        t_in_detour = false;
        if (log_it) MM_LOG("minimap: the plugin's radar detour returned\n");
        c.esp += 4;  // ret (cdecl)
        return;
      }
      LoadPlugin(c);
    }
  }
#endif
  f_00D498A0_lifted(c);
}

}  // namespace recomp::gen
