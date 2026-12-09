#include <vise/ped_spawn.hpp>

#include <bit>
#include <cstdint>
#include <cstdio>

namespace {

int g_failures = 0;

void check(bool condition, const char* expr, int line)
{
    if (!condition) {
        std::fprintf(stderr, "FAIL [line %d]: %s\n", line, expr);
        ++g_failures;
    }
}

#define CHECK(expr) check((expr), #expr, __LINE__)

struct Ctx {
    uint64_t* args;
    uint64_t* result;
    int32_t arg_count;
    int32_t reserved;
};

int g_request_calls = 0;
uint64_t g_request_model = 0u;
int g_loaded_calls = 0;
uint64_t g_loaded_result = 1u;
int g_create_calls = 0;
uint64_t g_create_args[13]{};
uint64_t g_create_result = 0x1234u;

void fake_request_model(Ctx* ctx)
{
    ++g_request_calls;
    g_request_model = ctx->args[0];
    ctx->result[0] = 0u;
}

void fake_model_loaded(Ctx* ctx)
{
    ++g_loaded_calls;
    ctx->result[0] = g_loaded_result;
}

void fake_create_ped(Ctx* ctx)
{
    ++g_create_calls;
    for (int i = 0; i < 13; ++i)
        g_create_args[i] = ctx->args[i];
    ctx->result[0] = g_create_result;
}

void fault_handler(Ctx*)
{
    const volatile uintptr_t addr = 0x40u;
    *reinterpret_cast<volatile int*>(addr) = 1;
}

bool thread_ready() noexcept
{
    return true;
}

bool thread_not_ready() noexcept
{
    return false;
}

void reset_fakes()
{
    g_request_calls = 0;
    g_request_model = 0u;
    g_loaded_calls = 0;
    g_loaded_result = 1u;
    g_create_calls = 0;
    for (auto& arg : g_create_args)
        arg = 0u;
    g_create_result = 0x1234u;
}

vise::core::NativeCallContext valid_call(uint64_t model, float x, float y, float z, float heading)
{
    vise::core::NativeCallContext ctx{};
    ctx.push_u64(model);
    const uint64_t lo = static_cast<uint64_t>(std::bit_cast<uint32_t>(x)) |
                        (static_cast<uint64_t>(std::bit_cast<uint32_t>(y)) << 32u);
    ctx.push_u64(lo);
    ctx.push_u64(static_cast<uint64_t>(std::bit_cast<uint32_t>(z)));
    ctx.push_f32(heading);
    return ctx;
}

void test_submits_both_natives_with_expected_cells()
{
    reset_fakes();
    vise::core::PedSpawnNative native{};
    native.game.request_model = reinterpret_cast<void*>(&fake_request_model);
    native.game.model_loaded = reinterpret_cast<void*>(&fake_model_loaded);
    native.game.create_ped = reinterpret_cast<void*>(&fake_create_ped);
    native.thread_ready = &thread_ready;

    auto ctx = valid_call(0xAABBCCDDu, 12.5f, -4.25f, 30.0f, 1.5f);
    const vise_status_t status = vise::core::ped_spawn_native(&native, ctx);

    CHECK(status == VISE_OK);
    CHECK(ctx.return_i32() == 1);
    CHECK(g_request_calls == 1);
    CHECK(g_request_model == 0xAABBCCDDu);
    CHECK(g_create_calls == 1);
    CHECK(g_create_args[0] == 0xAABBCCDDu);
    CHECK(g_create_args[3] == static_cast<uint64_t>(std::bit_cast<uint32_t>(1.5f)));
    CHECK(g_create_args[4] == 0u);
    CHECK(g_create_args[5] == 0u);
    CHECK(g_create_args[6] == 0u);
    CHECK(g_create_args[7] == 0u);
    CHECK(g_create_args[8] == 0u);
    CHECK(g_create_args[9] == 1u);
    CHECK(g_create_args[10] == 0u);
    CHECK(g_create_args[11] == 0u);
    CHECK(g_create_args[12] == 0u);
}

void test_rejects_bad_input_without_calling_the_game()
{
    reset_fakes();
    vise::core::PedSpawnNative native{};
    native.game.request_model = reinterpret_cast<void*>(&fake_request_model);
    native.game.model_loaded = reinterpret_cast<void*>(&fake_model_loaded);
    native.game.create_ped = reinterpret_cast<void*>(&fake_create_ped);
    native.thread_ready = &thread_ready;

    auto zero_model = valid_call(0u, 0.0f, 0.0f, 0.0f, 0.0f);
    CHECK(vise::core::ped_spawn_native(&native, zero_model) == VISE_ERR_INVALID_ARG);

    auto bad_coords = valid_call(1u, 0.0f, 0.0f, 0.0f, 0.0f);
    bad_coords.args[1] = 0x7FC00000u; // x = NaN
    CHECK(vise::core::ped_spawn_native(&native, bad_coords) == VISE_ERR_INVALID_ARG);

    auto short_call = valid_call(1u, 0.0f, 0.0f, 0.0f, 0.0f);
    short_call.arg_count = 3u;
    CHECK(vise::core::ped_spawn_native(&native, short_call) == VISE_ERR_INVALID_ARG);

    CHECK(g_request_calls == 0);
    CHECK(g_create_calls == 0);
}

void test_refuses_game_bounds_without_calling_the_game()
{
    reset_fakes();
    vise::core::PedSpawnNative native{};
    native.game.request_model = reinterpret_cast<void*>(&fake_request_model);
    native.game.model_loaded = reinterpret_cast<void*>(&fake_model_loaded);
    native.game.create_ped = reinterpret_cast<void*>(&fake_create_ped);
    native.thread_ready = &thread_ready;

    const float outside[] = {32768.0f, -32768.0f};
    for (const float value : outside) {
        auto east_west = valid_call(1u, value, 0.0f, 30.0f, 0.0f);
        CHECK(vise::core::ped_spawn_native(&native, east_west) == VISE_OK);
        CHECK(east_west.return_i32() == -1);

        auto north_south = valid_call(1u, 0.0f, value, 30.0f, 0.0f);
        CHECK(vise::core::ped_spawn_native(&native, north_south) == VISE_OK);
        CHECK(north_south.return_i32() == -1);
    }
    CHECK(g_request_calls == 0);
    CHECK(g_create_calls == 0);

    auto inside = valid_call(1u, 32767.0f, -32767.0f, 30.0f, 0.0f);
    CHECK(vise::core::ped_spawn_native(&native, inside) == VISE_OK);
    CHECK(inside.return_i32() == 1);
    CHECK(g_request_calls == 1);
    CHECK(g_create_calls == 1);
}

void test_reports_game_refusal()
{
    reset_fakes();
    g_create_result = 0u;
    vise::core::PedSpawnNative native{};
    native.game.request_model = reinterpret_cast<void*>(&fake_request_model);
    native.game.model_loaded = reinterpret_cast<void*>(&fake_model_loaded);
    native.game.create_ped = reinterpret_cast<void*>(&fake_create_ped);
    native.thread_ready = &thread_ready;

    auto ctx = valid_call(1u, 0.0f, 0.0f, 30.0f, 0.0f);
    CHECK(vise::core::ped_spawn_native(&native, ctx) == VISE_OK);
    CHECK(ctx.return_i32() == 0);
    CHECK(g_request_calls == 1);
    CHECK(g_create_calls == 1);
}

void test_refuses_off_thread()
{
    reset_fakes();
    vise::core::PedSpawnNative native{};
    native.game.request_model = reinterpret_cast<void*>(&fake_request_model);
    native.game.model_loaded = reinterpret_cast<void*>(&fake_model_loaded);
    native.game.create_ped = reinterpret_cast<void*>(&fake_create_ped);
    native.thread_ready = &thread_not_ready;

    auto ctx = valid_call(1u, 0.0f, 0.0f, 0.0f, 0.0f);
    CHECK(vise::core::ped_spawn_native(&native, ctx) == VISE_ERR_UNAVAILABLE);
    CHECK(g_request_calls == 0);
}

void test_a_loading_model_does_not_submit_a_create()
{
    reset_fakes();
    g_loaded_result = 0u;
    vise::core::PedSpawnNative native{};
    native.game.request_model = reinterpret_cast<void*>(&fake_request_model);
    native.game.model_loaded = reinterpret_cast<void*>(&fake_model_loaded);
    native.game.create_ped = reinterpret_cast<void*>(&fake_create_ped);
    native.thread_ready = &thread_ready;

    auto ctx = valid_call(1u, 0.0f, 0.0f, 0.0f, 0.0f);
    CHECK(vise::core::ped_spawn_native(&native, ctx) == VISE_OK);
    CHECK(ctx.return_i32() == 0);
    CHECK(g_request_calls == 1);
    CHECK(g_loaded_calls == 1);
    CHECK(g_create_calls == 0);
}

void test_a_fault_disables_the_native()
{
    reset_fakes();
    vise::core::PedSpawnNative native{};
    native.game.request_model = reinterpret_cast<void*>(&fault_handler);
    native.game.model_loaded = reinterpret_cast<void*>(&fake_model_loaded);
    native.game.create_ped = reinterpret_cast<void*>(&fake_create_ped);
    native.thread_ready = &thread_ready;

    auto first = valid_call(1u, 0.0f, 0.0f, 0.0f, 0.0f);
    CHECK(vise::core::ped_spawn_native(&native, first) == VISE_ERR_INTERNAL);
    CHECK(native.disabled.load());

    auto second = valid_call(1u, 0.0f, 0.0f, 0.0f, 0.0f);
    CHECK(vise::core::ped_spawn_native(&native, second) == VISE_ERR_UNAVAILABLE);
}

} // namespace

int main()
{
    test_submits_both_natives_with_expected_cells();
    test_rejects_bad_input_without_calling_the_game();
    test_refuses_game_bounds_without_calling_the_game();
    test_reports_game_refusal();
    test_refuses_off_thread();
    test_a_loading_model_does_not_submit_a_create();
    test_a_fault_disables_the_native();
    if (g_failures != 0) {
        std::fprintf(stderr, "%d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("ped spawn tests passed\n");
    return 0;
}
