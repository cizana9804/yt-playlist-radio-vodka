// Minimal VISE host v1.1 implementation used by both the ViceHook shim and the
// offline test harness. Only what the gta6-custom-radio core actually uses is
// implemented for real; natives/UI are reported as unavailable.
#pragma once
#include "vise_abi.h"
#include <cstdarg>

// level: 0 trace .. 4 error
typedef void (*HostLogSink)(int level, const char *text, void *user);

class ViseHost {
public:
    ViseHost();

    void setLogSink(HostLogSink sink, void *user);
    void logf(int level, const char *fmt, ...);
    void logRaw(int level, const char *text);

    // Optional native dispatch (only available when a real game is attached).
    // When unset, query_capability("natives") reports 0 and the plugin idles.
    typedef vise_status_t (*NativeInvokeFn)(void *user, uint64_t hash, vise_native_ctx_v1 *call_ctx);
    void setNativeBackend(NativeInvokeFn fn, void *user);

    // The table handed to vise_plugin_init().
    const vise_host_api_v1 *api() const { return &api_; }

    // Drive registered tick callbacks (game script thread).
    void dispatchTicks(double dt_seconds);

    int  tickCallbackCount() const { return tick_count_; }
    uint64_t tickDeliveries() const { return deliveries_; }
    bool  uiRegistered() const { return ui_registered_; }

private:
    static void VISE_CALL s_log(void *ctx, vise_log_level_t level, vise_str_view_t msg);
    static vise_status_t VISE_CALL s_register_tick(void *ctx, vise_tick_fn fn, void *user, vise_handle_t *out);
    static vise_status_t VISE_CALL s_unregister_tick(void *ctx, vise_handle_t handle);
    static vise_status_t VISE_CALL s_query_capability(void *ctx, vise_str_view_t name, int32_t *out_present);
    static vise_status_t VISE_CALL s_register_ui(void *ctx, vise_str_view_t tab, vise_ui_fn fn, void *user, vise_handle_t *out);
    static vise_status_t VISE_CALL s_unregister_ui(void *ctx, vise_handle_t handle);
    static vise_status_t VISE_CALL s_invoke_native(void *ctx, uint64_t hash, vise_native_ctx_v1 *call_ctx);
    static vise_status_t VISE_CALL s_invoke_interface(void *ctx, uint32_t type_id, uint32_t slot, vise_native_ctx_v1 *call_ctx);
    static vise_status_t VISE_CALL s_resolve_native_name(void *ctx, vise_str_view_t name, uint64_t *out_hash);

    struct TickSlot {
        bool used;
        uint32_t generation;
        vise_tick_fn fn;
        void *user;
    };
    static const int kMaxTicks = 32;

    vise_host_api_v1 api_;
    HostLogSink sink_;
    void *sink_user_;
    TickSlot ticks_[kMaxTicks];
    int tick_count_;
    uint32_t next_id_;
    uint64_t deliveries_;
    bool ui_registered_;
    NativeInvokeFn native_fn_;
    void *native_user_;
};
