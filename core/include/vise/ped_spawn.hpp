#pragma once

// VISE::_CREATE_PED: asks the game to create one ped at a position, through
// the same PED::_CREATE_PED_OUTFIT path vise-menu uses. The game queues the
// spawn; this call only submits it and does not block. It cannot return or
// identify the ped: polling GET_CLOSEST_PED and comparing GET_ENTITY_MODEL can
// select an existing ped of the same model, so that poll is not proof of the
// ped this call created.
//
// Why this exists: the spawn is only useful while the player is close enough
// to see it. A world can keep a hundred people in its books, spawn the two or
// three near the player, and let the rest live in the simulation alone.
//
// Lua:
//   local ok = vise.native.call("VISE::_CREATE_PED", "u64,v3,f32->i32",
//                               model_hash, x, y, z, heading_radians)
//   model_hash   the model's 64-bit hash as a hex string ("0x...") or number
//   x, y         must satisfy |x| < 32768 and |y| < 32768 (the game's bound)
//   returns      1 when the game queued the request, 0 while the model is
//                still loading (call again), -1 when the coordinates are
//                outside the game's bound
//
// The ped arrives as a normal ambient ped. This call supplies no handle, so a
// caller can only make it a mission entity or delete it when it already has
// that handle from another source. The model is requested from streaming
// first; while it is still loading the call returns 0 and is safe to repeat.

#include <vise.h>
#include <vise/fault_guard.hpp>
#include <vise/native_registry.hpp>

#include <atomic>
#include <cstdint>

namespace vise::core {

inline constexpr uint64_t ped_spawn_native_hash = 0x5649534550454431ull; // "VISEPED1"
inline constexpr const char* ped_spawn_native_name = "VISE::_CREATE_PED";
inline constexpr uint32_t ped_spawn_native_args = 4u; // model + v3 + heading

// The game functions the native calls, at their addresses in the running game
// (or fakes, in tests). Both are GTA VI native handlers: void(ctx*) where ctx
// points at 32-byte-aligned arg/result qword arrays.
struct PedSpawnGame {
    void* request_model = nullptr; // STREAMING::REQUEST_MODEL (model)
    void* model_loaded = nullptr;  // STREAMING::HAS_MODEL_LOADED (model)
    void* create_ped = nullptr;    // PED::_CREATE_PED_OUTFIT (13 cells)
};

// What the native needs at run time; `user` of ped_spawn_native.
struct PedSpawnNative {
    PedSpawnGame game{};
    // True on a thread where the game's functions may be called (the game
    // script thread). Required.
    bool (*thread_ready)() noexcept = nullptr;
    // Told about a fault in one call ("request_model", "create_ped"). Optional.
    void (*on_fault)(const char* step, const void* target,
                     const FaultReport& report) noexcept = nullptr;
    // Set after any fault: the native then refuses every call.
    std::atomic<bool> disabled{false};
};

vise_status_t ped_spawn_native(void* user, NativeCallContext& ctx) noexcept;

} // namespace vise::core
