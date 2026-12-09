#include <vise/ped_spawn.hpp>

#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace vise::core {
namespace {

// GTA VI native handlers take a context of two qword arrays. The same shape is
// in core_dll.cpp; keep this copy private so the core header stays C++-clean.
struct GameNativeCallCtx {
    uint64_t* args;
    uint64_t* result;
    int32_t arg_count;
    int32_t reserved;
};

using GameNativeHandler = void (*)(GameNativeCallCtx*);

constexpr std::size_t kMaxArgs = 32u;
// PED::_CREATE_PED_OUTFIT rejects |x| or |y| at or beyond this bound.
constexpr float kSpawnCoordLimit = 32768.0f;

float pos_x(uint64_t lo) noexcept
{
    return std::bit_cast<float>(static_cast<uint32_t>(lo));
}

float pos_y(uint64_t lo) noexcept
{
    return std::bit_cast<float>(static_cast<uint32_t>(lo >> 32u));
}

float pos_z(uint64_t hi) noexcept
{
    return std::bit_cast<float>(static_cast<uint32_t>(hi));
}

struct HandlerCall {
    GameNativeHandler handler = nullptr;
    GameNativeCallCtx ctx{};
};

void call_handler_thunk(void* user)
{
    auto& call = *static_cast<HandlerCall*>(user);
    call.handler(&call.ctx);
}

bool call_handler(const PedSpawnNative& native, const char* step, void* handler,
                  uint64_t* args, uint32_t count, uint64_t* result) noexcept
{
    if (!handler)
        return false;
    alignas(32) uint64_t arg_cells[kMaxArgs]{};
    alignas(32) uint64_t result_cells[16]{};
    for (uint32_t i = 0u; i < count && i < kMaxArgs; ++i)
        arg_cells[i] = args[i];

    HandlerCall call{
        reinterpret_cast<GameNativeHandler>(handler),
        GameNativeCallCtx{arg_cells, result_cells, static_cast<int32_t>(count), 0},
    };
    const FaultReport report = invoke_guarded(call_handler_thunk, &call);
    if (report.faulted) {
        if (native.on_fault)
            native.on_fault(step, handler, report);
        return false;
    }
    if (result)
        *result = result_cells[0];
    return true;
}

} // namespace

vise_status_t ped_spawn_native(void* user, NativeCallContext& ctx) noexcept
{
    auto& native = *static_cast<PedSpawnNative*>(user);
    if (native.disabled.load(std::memory_order_acquire))
        return VISE_ERR_UNAVAILABLE;
    if (!native.thread_ready || !native.thread_ready())
        return VISE_ERR_UNAVAILABLE;
    if (ctx.arg_count < ped_spawn_native_args)
        return VISE_ERR_INVALID_ARG;

    const uint64_t model = ctx.arg_u64(0);
    const uint64_t pos_lo = ctx.arg_u64(1);
    const uint64_t pos_hi = ctx.arg_u64(2);
    const float heading = ctx.arg_f32(3);
    const float x = pos_x(pos_lo);
    const float y = pos_y(pos_lo);
    const float z = pos_z(pos_hi);
    if (model == 0u || !std::isfinite(x) || !std::isfinite(y) ||
        !std::isfinite(z) || !std::isfinite(heading)) {
        return VISE_ERR_INVALID_ARG;
    }
    // The game's validator refuses these coordinates, so report the refusal
    // without submitting a call the game would ignore.
    if (std::fabs(x) >= kSpawnCoordLimit || std::fabs(y) >= kSpawnCoordLimit) {
        ctx.set_return_i32(-1);
        return VISE_OK;
    }

    // Ask streaming to bring the model in. A model that is not ready yet can
    // still be spawned later; the caller retries with the same request.
    uint64_t request_args[1]{model};
    if (!call_handler(native, "request_model", native.game.request_model,
                      request_args, 1u, nullptr)) {
        native.disabled.store(true, std::memory_order_release);
        return VISE_ERR_INTERNAL;
    }

    uint64_t loaded = 0u;
    if (!call_handler(native, "model_loaded", native.game.model_loaded,
                      request_args, 1u, &loaded)) {
        native.disabled.store(true, std::memory_order_release);
        return VISE_ERR_INTERNAL;
    }
    if (loaded == 0u) {
        // 0 means "still loading, call again". Do not submit a create for a
        // model the game cannot resolve yet.
        ctx.set_return_i32(0);
        return VISE_OK;
    }

    // PED::_CREATE_PED_OUTFIT (13 cells), the same call vise-menu's async
    // spawner makes. The padded cell and the zero resource id are required.
    uint64_t create_args[13]{};
    create_args[0] = model;
    create_args[1] = pos_lo;
    create_args[2] = pos_hi;
    create_args[3] = static_cast<uint64_t>(
        std::bit_cast<uint32_t>(heading));
    create_args[4] = 0u; // bRegisterAsNetworkObject
    create_args[5] = 0u; // bScriptHostPed
    create_args[6] = 0u; // unread padding
    create_args[7] = 0u; // outfit spec, low
    create_args[8] = 0u; // outfit spec, high
    create_args[9] = 1u; // apply ground height offset
    create_args[10] = 0u; // optional meta tags
    create_args[11] = 0u; // callback handle
    create_args[12] = 0u; // script resource id: 0, never -1

    uint64_t task = 0u;
    if (!call_handler(native, "create_ped", native.game.create_ped,
                      create_args, 13u, &task)) {
        native.disabled.store(true, std::memory_order_release);
        return VISE_ERR_INTERNAL;
    }

    // _CREATE_PED_OUTFIT returns its u64 async task handle; zero means no
    // request was queued, which the header reports as 0.
    ctx.set_return_i32(task != 0u ? 1 : 0);
    return VISE_OK;
}

} // namespace vise::core
