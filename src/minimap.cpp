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

#include <atomic>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <unordered_map>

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
  MM_LOG("minimap: loading VIMinimap.asi\n");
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

enum : uint32_t {  // the game's script commands (hashes as in bench.cpp / pad_feedback.cpp)
  N_GET_PLAYER_ID = 0x62E319C6,
  N_CONVERT_INT_TO_PLAYERINDEX = 0x5996315E,
  N_GET_PLAYER_CHAR = 0x511454A9,
  N_GET_CHAR_COORDINATES = 0x2B5C06E6,
  N_GET_CHAR_HEADING = 0x057A3AC7,
  N_IS_CHAR_IN_ANY_CAR = 0x71184DA3,
  N_GET_CAR_CHAR_IS_USING = 0x1B067237,
  N_GET_CAR_SPEED = 0x16DD2D00,
  N_GET_TIME_OF_DAY = 0x384B3876,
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

// Fills the plugin's frame from the game and calls MM_Frame, as the script
// does on a tick. Only what the game's own commands give for sure: the
// player's place and heading, in a car or not, speed, the clock. (The
// camera's heading, health bars, blips, the route and the wanted tint are
// not fed yet.)
void FeedPlugin(Ctx& c) {
  if (!g_mm_frame.load()) {
    const gaddr f = BindImport("VIMinimap.asi", "MM_Frame");
    if (!f) return;
    g_mm_frame.store(f);
    MM_LOG("minimap: MM_Frame is at %08X\n", unsigned(f));
  }
  hook::KeepRegs keep(c);
  const uint32_t esp0 = c.esp;
  c.esp -= natives::kSize + sizeof(MMFrame) + 0x20;
  const uint32_t base = uint32_t(c.esp) & ~0xFu;
  c.esp = base;
  const uint32_t frame = base + natives::kSize;
  std::memset(GPtr(frame), 0, sizeof(MMFrame));
  MMFrame f{};
  f.r0 = -1.f;
  f.zoom_mul = 1.f;
  f.stamina = -1.f;
  f.bars = 0;
  const uint32_t out = base + natives::kOut;
  if (CallGuest(c, natives::kFindPlayerPed, {}) != 0) {
    const uint32_t player = Cmd(c, base, N_CONVERT_INT_TO_PLAYERINDEX, {Cmd(c, base, N_GET_PLAYER_ID, {})});
    Cmd(c, base, N_GET_PLAYER_CHAR, {player, out});
    const uint32_t ped = Rd32(out);
    if (ped != 0) {
      Cmd(c, base, N_GET_CHAR_COORDINATES, {ped, out, out + 4, out + 8});
      f.x = AsFloat(Rd32(out));
      f.y = AsFloat(Rd32(out + 4));
      f.z = AsFloat(Rd32(out + 8));
      Cmd(c, base, N_GET_CHAR_HEADING, {ped, out});
      f.ped_heading = AsFloat(Rd32(out));
      f.cam_heading = f.ped_heading;
      const bool in_car = (Cmd(c, base, N_IS_CHAR_IN_ANY_CAR, {ped}) & 0xFF) != 0;
      f.flags = 1 | 128 | (in_car ? 2 : 0);
      if (in_car) {
        Cmd(c, base, N_GET_CAR_CHAR_IS_USING, {ped, out});
        const uint32_t car = Rd32(out);
        if (car != 0) {
          Cmd(c, base, N_GET_CAR_SPEED, {car, out});
          f.speed = AsFloat(Rd32(out));
        }
      }
      Cmd(c, base, N_GET_TIME_OF_DAY, {out, out + 4});
      f.hour = float(int32_t(Rd32(out))) + float(int32_t(Rd32(out + 4))) / 60.f;
    }
  }
  std::memcpy(GPtr(frame), &f, sizeof f);
  static std::atomic<bool> first{false};
  if (!first.exchange(true))
    MM_LOG("minimap: first frame fed: at %.1f,%.1f,%.1f heading %.0f, flags %d, %.2f h\n", f.x, f.y, f.z, f.ped_heading,
           f.flags, f.hour);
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
