// Engine commands for the macOS build only; the iOS app does not contain them.
//
// "cmd <text>" in the input script (input_script.cpp) queues a command here, which the game's main
// thread runs at the start of its next frame:
//
//   peek <hex> [words]     print guest memory; a leading * follows a pointer first
//   poke <hex> <hex>       store a word
//   hold <hex> <hex>       store a word every frame ("hold off" ends it)
//   scene <name>           open one of the game's scenes on top, by its class name
//   swap <name>            go back to or replace with that scene
//   step <n>               the step at which ccSceneBossBattleRoot01 opens next (0-18)
//   unlock                 open every character (do not save afterwards)
//   names / scenes         print every scene class / the open scenes
//
// Addresses belong to default.xex 0.0.0.9 (title 4E4D085C, media 2576927D).

#include "nuns3_pch.h"

#include <bit>
#include <cstdio>
#include <mutex>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

REX_EXTERN(sub_8266B2A8);
REX_EXTERN(sub_8266B6E8);

namespace {
std::mutex g_lock;
std::vector<std::string> g_commands;
std::vector<std::pair<std::string, uint32_t>> g_held;

bool Readable(uint32_t address) {
  return address % 4 == 0 && ((address >= 0x40000000 && address < 0x80000000) ||
                              (address >= 0x82000000 && address < 0x82C30000) ||
                              (address >= 0xA0000000 && address < 0xFFFF0000));
}

// "82770000", "*82770000+e0" or "**82770000+18+40": each * follows one pointer, after which the
// next offset is added. Returns 0 when a pointer on the way is not one.
uint32_t Resolve(uint8_t* base, const std::string& text) {
  size_t stars = text.find_first_not_of('*');
  if (stars == std::string::npos) return 0;
  std::istringstream parts(text.substr(stars));
  std::string part;
  uint32_t at = 0;
  for (size_t i = 0; std::getline(parts, part, '+'); ++i) {
    if (i > 0 && i <= stars) {
      if (!Readable(at)) return 0;
      at = REX_LOAD_U32(at);
    }
    at += static_cast<uint32_t>(std::strtoul(part.c_str(), nullptr, 16));
  }
  return Readable(at) ? at : 0;
}

// The engine's object, whose word 16 is the scene manager, and the head of the list of scene classes
// (+4 next, +8 name). The manager holds a count and, from word 5 on, the stack of open scenes (+8 name).
constexpr uint32_t kEngine = 0x829A9878;
constexpr uint32_t kSceneRegistry = 0x829F342C;

int g_step = 0;

std::string Text(uint8_t* base, uint32_t at) {
  std::string text;
  if (at < 0x82000000 || at >= 0x82C30000) return text;
  for (;; ++at) {
    const char c = static_cast<char>(REX_LOAD_U8(at));
    if (!c) break;
    text += c;
  }
  return text;
}

void PrintScenes(uint8_t* base) {
  const uint32_t manager = REX_LOAD_U32(kEngine + 16);
  if (!Readable(manager)) {
    std::fprintf(stderr, "scenes: none\n");
    return;
  }
  const uint32_t count = REX_LOAD_U32(manager);
  std::fprintf(stderr, "scenes:");
  for (uint32_t i = 0; i < count && i < 32; ++i) {
    const uint32_t scene = REX_LOAD_U32(manager + 24 + 4 * i);
    if (!Readable(scene)) continue;
    // A scene's first virtual function is "lis r11,high; addi r3,r11,low; blr": its class record.
    const uint32_t method = REX_LOAD_U32(REX_LOAD_U32(scene));
    uint32_t record = 0;
    for (uint32_t word = 0; word < 4; ++word) {
      const uint32_t code = REX_LOAD_U32(method + 4 * word);
      const uint32_t low = static_cast<uint32_t>(static_cast<int16_t>(code & 0xFFFF));
      if (code >> 26 == 15) record = low << 16;
      if (code >> 26 == 14) record += low;
    }
    std::fprintf(stderr, " %s@%08X", Readable(record) ? Text(base, REX_LOAD_U32(record + 8)).c_str() : "?", scene);
  }
  std::fprintf(stderr, "\n");
}

void Run(PPCContext& ctx, uint8_t* base, const std::string& text) {
  std::istringstream words(text);
  std::string name;
  words >> name;
  if (name == "peek") {
    std::string where;
    uint32_t count = 16;
    words >> where >> count;
    const uint32_t at = Resolve(base, where);
    if (!at) {
      std::fprintf(stderr, "peek %s: not readable\n", where.c_str());
      return;
    }
    for (uint32_t i = 0; i < count; ++i) {
      if (i % 8 == 0) std::fprintf(stderr, "%speek %08X:", i ? "\n" : "", at + 4 * i);
      std::fprintf(stderr, " %08X", REX_LOAD_U32(at + 4 * i));
    }
    std::fprintf(stderr, "\n");
  } else if (name == "poke" || name == "hold") {
    std::string where, value;
    words >> where >> value;
    if (where == "off") {
      g_held.clear();
      return;
    }
    const uint32_t word = static_cast<uint32_t>(std::strtoul(value.c_str(), nullptr, 16));
    if (name == "hold") {
      g_held.emplace_back(where, word);
    } else if (const uint32_t at = Resolve(base, where)) {
      REX_STORE_U32(at, word);
    }
  } else if (name == "floats") {
    // "floats <below> <gap>": heap addresses of a number above 0 and below <below> whose neighbour <gap> bytes on is <below>.
    float most = 100;
    uint32_t gap = 8, found = 0;
    words >> most >> gap;
    const uint32_t wanted = std::bit_cast<uint32_t>(most);
    for (uint32_t page = 0x40000000; page < 0x50000000; page += 0x1000) {
      if (!Readable(page) || !Readable(page + 0xFFC)) continue;
      for (uint32_t at = page; at < page + 0x1000 - gap; at += 4) {
        if (REX_LOAD_U32(at + gap) != wanted) continue;
        const float now = std::bit_cast<float>(uint32_t(REX_LOAD_U32(at)));
        if (now > 0.5f && now < most && ++found <= 200) std::fprintf(stderr, "float %08X %g\n", at, now);
      }
    }
    std::fprintf(stderr, "floats: %u\n", found);
  } else if (name == "step") {
    words >> g_step;
  } else if (name == "unlock") {
    // One bit per character, read by the character grid (sub_82492DA8) and set by sub_826B71B0.
    for (uint32_t at = 0x82A0F718; at < 0x82A0F7C0; at += 4) REX_STORE_U32(at, 0xFFFFFFFF);
  } else if (name == "scenes") {
    PrintScenes(base);
  } else if (name == "names") {
    for (uint32_t at = REX_LOAD_U32(kSceneRegistry); Readable(at); at = REX_LOAD_U32(at + 4)) {
      std::fprintf(stderr, "scene name: %s\n", Text(base, REX_LOAD_U32(at + 8)).c_str());
    }
  } else if (name == "scene" || name == "swap") {
    std::string wanted;
    words >> wanted;
    const uint32_t manager = REX_LOAD_U32(kEngine + 16);
    for (uint32_t at = REX_LOAD_U32(kSceneRegistry); Readable(manager) && Readable(at); at = REX_LOAD_U32(at + 4)) {
      const uint32_t text_at = REX_LOAD_U32(at + 8);
      if (Text(base, text_at) != wanted) continue;
      PPCContext saved = ctx;
      ctx.r3.u64 = manager;
      ctx.r4.u64 = text_at;
      if (name == "scene") {
        sub_8266B2A8(ctx, base);
      } else {
        sub_8266B6E8(ctx, base);
      }
      ctx = saved;
      std::fprintf(stderr, "%s: %s\n", name.c_str(), wanted.c_str());
      return;
    }
    std::fprintf(stderr, "%s: no scene %s\n", name.c_str(), wanted.c_str());
  }
}
}  // namespace

void RunEngineCommand(const std::string& text) {
  std::lock_guard lock(g_lock);
  g_commands.push_back(text);
}


// The step a boss battle starts at: the shipped game always answers 0. The same code answers other
// questions of other classes, so only a battle's root scene (vtable 0x820D5C4C) gets the test's step.
REX_EXTERN(__imp__sub_82721778);
REX_HOOK_RAW(sub_82721778) {
  const bool root = g_step > 0 && Readable(ctx.r3.u32) && REX_LOAD_U32(ctx.r3.u32) == 0x820D5C4C;
  __imp__sub_82721778(ctx, base);
  if (root) ctx.r3.u64 = uint32_t(g_step);
}

// One pass of the game's main loop.
REX_EXTERN(__imp__sub_827EF728);
REX_HOOK_RAW(sub_827EF728) {
  std::vector<std::string> commands;
  {
    std::lock_guard lock(g_lock);
    commands.swap(g_commands);
  }
  for (const std::string& command : commands) Run(ctx, base, command);
  for (const auto& [where, word] : g_held) {
    if (const uint32_t at = Resolve(base, where)) REX_STORE_U32(at, word);
  }
  __imp__sub_827EF728(ctx, base);
}
