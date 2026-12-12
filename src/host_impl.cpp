#include "host_impl.h"
#include <cstdio>
#include <cstring>
#include <windows.h>

ViseHost::ViseHost()
    : sink_(nullptr), sink_user_(nullptr), tick_count_(0), next_id_(1),
      deliveries_(0), ui_registered_(false), native_fn_(nullptr), native_user_(nullptr)
{
    std::memset(&api_, 0, sizeof(api_));
    api_.size = (uint32_t)sizeof(api_);
    api_.abi_major = VISE_ABI_MAJOR;
    api_.abi_minor = VISE_ABI_MINOR;
    api_.ctx = this;
    api_.log = &ViseHost::s_log;
    api_.register_tick = &ViseHost::s_register_tick;
    api_.unregister_tick = &ViseHost::s_unregister_tick;
    api_.query_capability = &ViseHost::s_query_capability;
    api_.register_ui = &ViseHost::s_register_ui;
    api_.unregister_ui = &ViseHost::s_unregister_ui;
    api_.invoke_native = &ViseHost::s_invoke_native;
    api_.invoke_interface = &ViseHost::s_invoke_interface;
    api_.resolve_native_name = &ViseHost::s_resolve_native_name;
    std::memset(ticks_, 0, sizeof(ticks_));
}

void ViseHost::setLogSink(HostLogSink sink, void *user)
{
    sink_ = sink;
    sink_user_ = user;
}

void ViseHost::setNativeBackend(NativeInvokeFn fn, void *user)
{
    native_fn_ = fn;
    native_user_ = user;
}

void ViseHost::logRaw(int level, const char *text)
{
    if (sink_ && text)
        sink_(level, text, sink_user_);
}

void ViseHost::logf(int level, const char *fmt, ...)
{
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(buf, sizeof(buf), _TRUNCATE, fmt, ap);
    va_end(ap);
    logRaw(level, buf);
}

void ViseHost::dispatchTicks(double dt)
{
    for (int i = 0; i < kMaxTicks; ++i) {
        if (ticks_[i].used && ticks_[i].fn) {
            ticks_[i].fn(ticks_[i].user, dt);
            ++deliveries_;
        }
    }
}

void VISE_CALL ViseHost::s_log(void *ctx, vise_log_level_t level, vise_str_view_t msg)
{
    ViseHost *self = static_cast<ViseHost *>(ctx);
    if (!self || !msg.data)
        return;
    char buf[2048];
    size_t n = msg.len < sizeof(buf) - 1 ? msg.len : sizeof(buf) - 1;
    std::memcpy(buf, msg.data, n);
    buf[n] = 0;
    // The core prefixes its own lines with "custom-radio:" already; keep them.
    if (self->sink_)
        self->sink_((int)level, buf, self->sink_user_);
    else
        OutputDebugStringA(buf);
}

vise_status_t VISE_CALL ViseHost::s_register_tick(void *ctx, vise_tick_fn fn, void *user, vise_handle_t *out)
{
    ViseHost *self = static_cast<ViseHost *>(ctx);
    if (!self || !fn || !out)
        return VISE_ERR_INVALID_ARG;
    for (int i = 0; i < kMaxTicks; ++i) {
        if (!self->ticks_[i].used) {
            self->ticks_[i].used = true;
            self->ticks_[i].generation = 1;
            self->ticks_[i].fn = fn;
            self->ticks_[i].user = user;
            ++self->tick_count_;
            out->id = (uint32_t)(i + 1);
            out->generation = 1;
            return VISE_OK;
        }
    }
    return VISE_ERR_OUT_OF_MEMORY;
}

vise_status_t VISE_CALL ViseHost::s_unregister_tick(void *ctx, vise_handle_t handle)
{
    ViseHost *self = static_cast<ViseHost *>(ctx);
    if (!self || handle.id == 0 || handle.id > (uint32_t)kMaxTicks)
        return VISE_ERR_NOT_FOUND;
    TickSlot &slot = self->ticks_[handle.id - 1];
    if (!slot.used || slot.generation != handle.generation)
        return VISE_ERR_NOT_FOUND;
    slot.used = false;
    slot.fn = nullptr;
    slot.user = nullptr;
    --self->tick_count_;
    return VISE_OK;
}

vise_status_t VISE_CALL ViseHost::s_query_capability(void *ctx, vise_str_view_t name, int32_t *out_present)
{
    ViseHost *self = static_cast<ViseHost *>(ctx);
    if (!name.data || !out_present)
        return VISE_ERR_INVALID_ARG;
    *out_present = 0;
    struct Cap { const char *name; int32_t present; };
    // script_tick is real (driven by ViceHook's scriptRegister).
    // natives is live only when the game attached a native backend (ViceHook
    // nativeCall is available). overlay/ui stay absent so the plugin uses its
    // own GDI overlay instead of expecting VISE's.
    const Cap caps[] = {
        {"script_tick", 1},
        {"natives", self && self->native_fn_ ? 1 : 0},
        {"overlay", 0},
        {"ui", 0},
        {"hot_reload", 0},
    };
    for (const Cap &c : caps) {
        size_t len = std::strlen(c.name);
        if (name.len == len && std::memcmp(name.data, c.name, len) == 0) {
            *out_present = c.present;
            return VISE_OK;
        }
    }
    return VISE_OK; // unknown capability => VISE_OK with 0
}

vise_status_t VISE_CALL ViseHost::s_register_ui(void *ctx, vise_str_view_t tab, vise_ui_fn fn, void *user, vise_handle_t *out)
{
    (void)tab; (void)fn; (void)user;
    ViseHost *self = static_cast<ViseHost *>(ctx);
    if (!self || !out)
        return VISE_ERR_INVALID_ARG;
    self->ui_registered_ = true;
    out->id = 100;
    out->generation = 1;
    return VISE_OK; // accepted, never dispatched (no overlay)
}

vise_status_t VISE_CALL ViseHost::s_unregister_ui(void *ctx, vise_handle_t handle)
{
    ViseHost *self = static_cast<ViseHost *>(ctx);
    if (!self || handle.id != 100)
        return VISE_ERR_NOT_FOUND;
    self->ui_registered_ = false;
    return VISE_OK;
}

vise_status_t VISE_CALL ViseHost::s_invoke_native(void *ctx, uint64_t hash, vise_native_ctx_v1 *call_ctx)
{
    ViseHost *self = static_cast<ViseHost *>(ctx);
    if (!self || !self->native_fn_)
        return VISE_ERR_UNAVAILABLE;
    return self->native_fn_(self->native_user_, hash, call_ctx);
}

vise_status_t VISE_CALL ViseHost::s_invoke_interface(void *ctx, uint32_t type_id, uint32_t slot, vise_native_ctx_v1 *call_ctx)
{
    (void)ctx; (void)type_id; (void)slot; (void)call_ctx;
    return VISE_ERR_UNAVAILABLE;
}

vise_status_t VISE_CALL ViseHost::s_resolve_native_name(void *ctx, vise_str_view_t name, uint64_t *out_hash)
{
    (void)ctx; (void)name; (void)out_hash;
    return VISE_ERR_NOT_FOUND;
}
