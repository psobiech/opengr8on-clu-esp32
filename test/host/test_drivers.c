// Host tests for TFBUS module drivers: the real driver sources are compiled against stubs of the
// bus queue / Lua event API, and their output is compared with frames captured from a real CLU
// (clu firmware/tfbus_capture_20261014_171505.log).
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "clu_lua.h"
#include "esp_timer.h"
#include "fake_nvs.h"
#include "lauxlib.h"
#include "lualib.h"
#include "tfbus_drivers.h"
#include "tfbus_master.h"

static int failures;

static void check(const char *name, int cond)
{
    printf("%s %s\n", cond ? "ok  " : "FAIL", name);
    failures += !cond;
}

// ---------------------------------------------------------------- stubs: bus queue
static char s_frames[32768];
static size_t s_flen;

static bool s_queue_full; // bus queue full: tfbus_master_queue() fails
esp_err_t tfbus_master_queue(const uint8_t *f, size_t len)
{
    if (s_queue_full) {
        return ESP_ERR_TIMEOUT;
    }
    for (size_t i = 0; i < len; i++) {
        s_flen += sprintf(s_frames + s_flen, "%02x", f[i]);
    }
    s_frames[s_flen++] = ' ';
    s_frames[s_flen] = 0;
    return ESP_OK;
}

static int count_frames(const char *log, const char *prefix)
{
    int n = 0;
    for (const char *p = log; *p; p = strchr(p, ' ') + 1) {
        n += strncmp(p, prefix, strlen(prefix)) == 0;
    }
    return n;
}

static void frames_reset(void)
{
    s_flen = 0;
    s_frames[0] = 0;
}

static void check_frames(const char *name, const char *want)
{
    int ok = strcmp(s_frames, want) == 0;
    check(name, ok);
    if (!ok) {
        printf("  got  %s\n  want %s\n", s_frames, want);
    }
}

static const tfbus_driver_t *s_registered[16];
static int s_nregistered;
void tfbus_driver_register(const tfbus_driver_t *d) { s_registered[s_nregistered++] = d; }

static lua_Number s_feat[32]; // last value stored per feature index (Lua hook path)

void tfbus_obj_store(lua_State *L, int obj, int idx, lua_Number v)
{
    if (idx >= 0 && idx < 32) {
        s_feat[idx] = v;
    }
    lua_getfield(L, obj, "_f");
    lua_pushnumber(L, v);
    lua_rawseti(L, -2, idx);
    lua_pop(L, 1);
}

// ---------------------------------------------------------------- stubs: Lua event API
static char s_posts[8192];
static size_t s_plen;

void clu_lua_post_event(const char *n, int ev)
{
    s_plen += sprintf(s_posts + s_plen, "%s!%d ", n, ev);
}

void clu_lua_post_number(const char *n, int idx, float v)
{
    s_plen += sprintf(s_posts + s_plen, "%s[%d]=%g ", n, idx, v);
}

void clu_lua_post_string(const char *n, int idx, const char *v)
{
    s_plen += sprintf(s_posts + s_plen, "%s[%d]=%s ", n, idx, v);
}

static void posts_reset(void)
{
    s_plen = 0;
    s_posts[0] = 0;
}

static void check_posts(const char *name, const char *want)
{
    int ok = strcmp(s_posts, want) == 0;
    check(name, ok);
    if (!ok) {
        printf("  got  %s\n  want %s\n", s_posts, want);
    }
}

// ---------------------------------------------------------------- stubs: esp_timer
static int64_t s_now_us;
int s_palm_min_buttons = 3;     // drv_host.h: CONFIG_CLU_TFBUS_SMART_PANEL_MULTI_PRESS
bool s_palm_to_button1 = false; // drv_host.h: CONFIG_CLU_TFBUS_SMART_PANEL_PALM_BUTTON1
int64_t esp_timer_get_time(void) { return s_now_us; }
// Timers are recorded and fired explicitly by the test (timers_advance).
struct esp_timer {
    esp_timer_create_args_t a;
    int64_t due_us; // 0 = stopped
    bool deleted;
};
static struct esp_timer s_timers[32];
static int s_ntimers;
esp_err_t esp_timer_create(const esp_timer_create_args_t *a, esp_timer_handle_t *h)
{
    if (s_ntimers >= 32) {
        return ESP_FAIL;
    }
    s_timers[s_ntimers].a = *a;
    *h = &s_timers[s_ntimers++];
    return ESP_OK;
}
esp_err_t esp_timer_start_once(esp_timer_handle_t h, uint64_t us)
{
    if (h) {
        h->due_us = s_now_us + (int64_t)us;
    }
    return ESP_OK;
}
esp_err_t esp_timer_stop(esp_timer_handle_t h)
{
    if (h) {
        h->due_us = 0;
    }
    return ESP_OK;
}
esp_err_t esp_timer_delete(esp_timer_handle_t h)
{
    if (!h || h->due_us) {
        return ESP_ERR_INVALID_STATE; // like ESP-IDF: a running timer cannot be deleted
    }
    h->deleted = true;
    return ESP_OK;
}
// tfbus_master_defer: queued like the bus task does, run by run_deferred() (timers_advance runs
// them right after firing, i.e. the bus task got to them before any further Lua call).
static struct {
    tfbus_defer_fn_t fn;
    tfbus_module_t *m;
    void *arg;
    uint32_t tag;
} s_defer[32];
static int s_ndefer;
static bool s_defer_full; // simulate a full queue: calls are dropped
bool tfbus_master_defer(tfbus_defer_fn_t fn, tfbus_module_t *m, void *arg, uint32_t tag)
{
    if (s_defer_full || s_ndefer >= 32) {
        return false;
    }
    s_defer[s_ndefer].fn = fn;
    s_defer[s_ndefer].m = m;
    s_defer[s_ndefer].arg = arg;
    s_defer[s_ndefer].tag = tag;
    s_ndefer++;
    return true;
}
static void run_deferred(void)
{
    for (int i = 0; i < s_ndefer; i++) {
        s_defer[i].fn(s_defer[i].m, s_defer[i].arg, s_defer[i].tag);
    }
    s_ndefer = 0;
}
// Fire due timers only (esp_timer task); their work waits in the defer queue.
static void timers_fire(int64_t us)
{
    s_now_us += us;
    for (int i = 0; i < s_ntimers; i++) {
        if (s_timers[i].deleted) {
            continue;
        }
        if (s_timers[i].due_us && s_timers[i].due_us <= s_now_us) {
            s_timers[i].due_us = 0;
            s_timers[i].a.callback(s_timers[i].a.arg);
        }
    }
}
static void timers_advance(int64_t us)
{
    timers_fire(us);
    run_deferred();
}

// ---------------------------------------------------------------- stubs: registry (ONE_WIRE_HUB counts)
static tfbus_module_t *s_registry[8];
static int s_registry_count;
int tfbus_master_count(void) { return s_registry_count; }
tfbus_module_t *tfbus_master_get(int i) { return i >= 0 && i < s_registry_count ? s_registry[i] : NULL; }

// ---------------------------------------------------------------- helpers
static lua_State *L;

// io_get(cls, ch, idx) as an integer; -1 if the driver left it to the stored value.
static lua_Integer lua_get_int(tfbus_module_t *m, int cls, int ch, int idx)
{
    int top = lua_gettop(L);
    bool pushed = m->drv->io_get(m, L, cls, ch, idx);
    lua_Integer v = pushed && lua_isinteger(L, -1) ? lua_tointeger(L, -1) : -1;
    lua_settop(L, top);
    return v;
}

static tfbus_module_t *s_created_modules[64]; // released by release_modules() at the end
static int s_created_module_count;
static void release_modules(void);
static void reset_module(tfbus_module_t *reset_target);

static tfbus_module_t *module(const tfbus_driver_t *drv, uint8_t addr)
{
    tfbus_module_t *m = calloc(1, sizeof *m);
    if (s_created_module_count < (int)(sizeof s_created_modules / sizeof s_created_modules[0])) {
        s_created_modules[s_created_module_count++] = m;
    }
    m->drv = drv;
    m->addr = addr;
    strcpy(m->name, "mod");
    return m;
}

// Lua object table on the stack top: {_f = {}}
static int new_obj(void)
{
    lua_newtable(L);
    lua_newtable(L);
    lua_setfield(L, -2, "_f");
    return lua_gettop(L);
}

static void lua_set(tfbus_module_t *m, int cls, int ch, int idx, lua_Number v)
{
    int obj = new_obj();
    lua_pushnumber(L, v);
    m->drv->io_set(m, L, obj, cls, ch, idx, lua_gettop(L));
    lua_settop(L, obj - 1);
}

static void lua_set_str(tfbus_module_t *m, int cls, int ch, int idx, const char *v)
{
    int obj = new_obj();
    lua_pushstring(L, v);
    m->drv->io_set(m, L, obj, cls, ch, idx, lua_gettop(L));
    lua_settop(L, obj - 1);
}

// s_frames ("aa<addr><type><payload><crc> ...") -> "type:payload ..." with trailing 00 bytes
// trimmed down to a 4-byte minimum (same normalisation as the capture-derived expectations).
static void frames_tokens(char *out, size_t cap)
{
    size_t o = 0;
    out[0] = 0;
    for (const char *p = s_frames; *p;) {
        const char *e = strchr(p, ' ');
        size_t n = (size_t)(e - p); // hex chars of the whole frame
        size_t pl = (n - 8) / 2;    // payload bytes: minus aa, addr, type, crc
        const char *pay = p + 6;
        while (pl > 4 && pay[2 * pl - 2] == '0' && pay[2 * pl - 1] == '0') {
            pl--;
        }
        o += snprintf(out + o, cap - o, "%.2s:%.*s ", p + 4, (int)(2 * pl), pay);
        p = e + 1;
    }
}

static void lua_exec(tfbus_module_t *m, int cls, int ch, int idx, int nargs, lua_Number a0)
{
    int obj = new_obj();
    if (nargs) {
        lua_pushnumber(L, a0);
    }
    m->drv->io_execute(m, L, obj, cls, ch, idx, obj + 1, nargs);
    lua_settop(L, obj - 1);
}

// execute with several numeric args; returns io_execute's result. Object left at the stack top
// slot `obj` if keep (caller pops), else popped.
static int lua_execn(tfbus_module_t *m, int cls, int ch, int idx, int nargs, const lua_Number *a)
{
    int obj = new_obj();
    for (int i = 0; i < nargs; i++) {
        lua_pushnumber(L, a[i]);
    }
    int r = m->drv->io_execute(m, L, obj, cls, ch, idx, obj + 1, nargs);
    lua_settop(L, obj - 1);
    return r;
}

// execute(idx, str [, ramp]) in a protected call (the driver may raise a Lua error); false on error.
static int exec_str_p(lua_State *Ls)
{
    tfbus_module_t *m = lua_touserdata(Ls, 1);
    int idx = (int)lua_tointeger(Ls, 2);
    int nargs = lua_gettop(Ls) - 3;
    lua_newtable(Ls);
    lua_setfield(Ls, 3, "_f");
    m->drv->io_execute(m, Ls, 3, 9, 0, idx, 4, nargs);
    return 0;
}

static bool lua_exec_str(tfbus_module_t *m, int idx, const char *str, int ramp)
{
    lua_pushcfunction(L, exec_str_p);
    lua_pushlightuserdata(L, m);
    lua_pushinteger(L, idx);
    lua_newtable(L);
    lua_pushstring(L, str);
    if (ramp >= 0) {
        lua_pushinteger(L, ramp);
    }
    bool ok = lua_pcall(L, ramp >= 0 ? 5 : 4, 0, 0) == LUA_OK;
    lua_settop(L, 0);
    return ok;
}

static void status(tfbus_module_t *m, const char *hexpl)
{
    uint8_t pl[64];
    size_t n = 0;
    for (const char *p = hexpl; *p;) {
        if (*p == ' ') {
            p++;
            continue;
        }
        unsigned b;
        sscanf(p, "%2x", &b);
        pl[n++] = (uint8_t)b;
        p += 2;
    }
    m->drv->on_status(m, pl, n);
}

int main(void)
{
    L = luaL_newstate();

    // ---------------- IO_MODULE_DIN_8
    {
        tfbus_module_t *m = module(&tfbus_drv_io_module_din8, 2);
        m->drv->io_new(m, 4, 0, "DOU0");
        m->drv->io_new(m, 4, 1, "DOU1");
        m->drv->io_new(m, 3, 0, "DIN0");
        frames_reset();
        m->drv->init(m);
        check_frames("IO_MODULE_DIN_8 init == capture (addr 2)",
            "aa02f006010901010157 aa02f009010f0400000100005a aa02f006010901010254 aa02f009010f0400010100005b "
            "aa02f006010901010452 aa02f009010f04000201000058 aa02f00601090101085e aa02f009010f04000301000059 "
            "aa02f006010901011046 aa02f009010f0400040100005e aa02f006010901012076 aa02f009010f0400050100005f "
            "aa02f006010901014016 aa02f009010f0400060100005c aa02f0060109010180d6 aa02f009010f0400070100005d "
            "aa02f0080104030000000056 aa02f009010f0400000000005b aa02f0080104030000010057 aa02f009010f0400010000005a "
            "aa02f0080104030000020054 aa02f009010f04000200000059 aa02f0080104030000030055 aa02f009010f04000300000058 "
            "aa02f0080104030000040052 aa02f009010f0400040000005f aa02f0080104030000050053 aa02f009010f0400050000005e "
            "aa02f0080104030000060050 aa02f009010f0400060000005d aa02f0080104030000070051 aa02f009010f0400070000005c ");

        frames_reset();
        lua_exec(m, 4, 1, 0, 0, 0); // DOU1:execute(0) Switch -> on
        check_frames("DOUT Switch ch1 -> ACTIVATE[0x02]", "aa02f006010801010255 ");

        posts_reset();
        status(m, "03 00 01 01 00 01 01 01 00 02 02 10 6c 09"); // first status: silent publish
        check_posts("IO first status publishes values only", "DIN0[0]=0 DOU0[0]=0 DOU1[0]=0 ");
        posts_reset();
        s_now_us = 1000000;
        status(m, "03 00 01 01 01 01 01 01 02 02 02 10 6c 09"); // DIN0 pressed, DOU1 on
        s_now_us = 1200000;
        status(m, "03 00 01 01 00 01 01 01 02 02 02 10 6c 09"); // DIN0 released after 200 ms
        check_posts("DIN press/release -> click, DOUT on event",
                    "DIN0[0]=1 DIN0!0 DIN0!1 DOU1[0]=1 DOU1!0 DOU1!1 DIN0[0]=0 DIN0!0 DIN0!2 DIN0!6 ");

        // Timed switch: DOU2:execute(1, 1500) -> on now, off after 1.5 s
        frames_reset();
        lua_exec(m, 4, 2, 1, 1, 1500);
        timers_advance(1499000);
        check_frames("DOUT SwitchOn(1500) -> ACTIVATE only before expiry", "aa02f006010801010453 ");
        frames_reset();
        timers_advance(1000);
        check_frames("DOUT SwitchOn(1500) -> DEACTIVATE at expiry", "aa02f006010901010452 ");
        frames_reset();
        lua_exec(m, 4, 3, 1, 1, 1000);
        lua_set(m, 4, 3, 0, 1); // untimed set cancels the timer
        timers_advance(2000000);
        check_frames("DOUT untimed set cancels pending revert",
                     "aa02f00601080101085f aa02f00601080101085f ");

        // Timer fired (revert queued for the bus task), then Lua switches before the bus task
        // ran it: the stale revert must not override the newer command.
        frames_reset();
        lua_exec(m, 4, 4, 1, 1, 1000);  // SwitchOn(1000) ch4: on, revert to off
        timers_fire(1000000);           // revert of ch4 queued
        lua_exec(m, 4, 4, 1, 0, 0);     // SwitchOn ch4 (untimed) before the bus task runs it
        frames_reset();
        run_deferred();
        check_frames("DOUT stale deferred revert dropped after newer command", "");

        // Defer queue full when the timer fires: the revert is dropped, the master's overdue
        // scan runs it by its deadline; a deferred call still queued then finds it done
        lua_exec(m, 4, 4, 1, 1, 1000);  // SwitchOn(1000) ch4
        s_defer_full = true;
        frames_reset();
        timers_advance(1000000);
        s_defer_full = false;
        check_frames("DOUT revert dropped with a full defer queue", "");
        m->drv->overdue(m);
        check_frames("DOUT overdue: dropped revert runs by deadline", "aa02f006010901011046 ");
        frames_reset();
        m->drv->overdue(m);
        check_frames("DOUT overdue: runs once", "");
        lua_exec(m, 4, 4, 1, 1, 1000);
        timers_fire(500000);
        frames_reset();
        m->drv->overdue(m);
        check_frames("DOUT overdue: timer not yet due untouched", "");
        timers_fire(500000);            // fire queued normally
        m->drv->overdue(m);             // overdue scan (other module's drop) runs first
        run_deferred();
        check_frames("DOUT overdue then queued fire: revert sent once", "aa02f006010901011046 ");

        // Lua reload: deinit stops and deletes pending timers (the master frees the context)
        lua_exec(m, 4, 2, 1, 1, 1500);
        frames_reset();
        reset_module(m);
        timers_advance(2000000);
        check_frames("DOUT deinit: pending revert never fires", "");
    }

    // ---------------- RELAY_DIN_4
    {
        tfbus_module_t *m = module(&tfbus_drv_relay_din4, 0x0b);
        frames_reset();
        m->drv->init(m);
        check_frames("RELAY_DIN_4 init == capture (addr 0x0b)",
            "aa0bf00601090101015e aa0bf007010b020000025c aa0bf009010f04000001000053 "
            "aa0bf00601090101025d aa0bf007010b020001025d aa0bf009010f04000101000052 "
            "aa0bf00601090101045b aa0bf007010b020002025e aa0bf009010f04000201000051 "
            "aa0bf006010901010857 aa0bf007010b020003025f aa0bf009010f04000301000050 "
            "aa0bf007010b020003025f aa0bf007010b020002025e aa0bf007010b020001025d aa0bf007010b020000025c ");

        // PowerSupplyVoltage: 02 02 10 record, 0.01 V (real CLU: 09 09 -> Value 23.13, Value% 96.375)
        m->drv->io_new(m, 12, 0, "POW");
        posts_reset();
        status(m, "02 01 01 01 00 02 02 10 09 09");
        status(m, "02 01 01 01 00 02 02 10 34 08"); // 21.00: change -2.13
        status(m, "02 01 01 01 00 02 02 10 d0 07"); // 20.00: out of range
        check_posts("RELAY_DIN_4 PowerSupplyVoltage: value, change, range",
                    "POW[0]=23.13 POW[1]=96.375 POW[0]=21 POW[1]=87.5 POW!0 POW!1 "
                    "POW[0]=20 POW[1]=83.3333 POW!0 POW!1 POW!3 ");

        // Sensitivity (3), MinValue (5), MaxValue (6) set from Lua; other channels / features ignored
        lua_set(m, 12, 0, 3, 0.1);
        lua_set(m, 12, 0, 5, 20.5);
        lua_set(m, 12, 0, 6, 21.5);
        lua_set(m, 12, 1, 3, 9);
        lua_set(m, 12, 0, 0, 99);
        posts_reset();
        status(m, "02 01 01 01 00 02 02 10 d5 07"); // 20.05: < 0.1 V change, still out of range
        status(m, "02 01 01 01 00 02 02 10 0c 08"); // 20.60: change, back in range, % of 21.5 V
        status(m, "02 01 01 01 00 02 02 10 70 08"); // 21.60: above the new MaxValue
        check_posts("RELAY_DIN_4 PowerSupplyVoltage: Sensitivity / MinValue / MaxValue from Lua",
                    "POW[0]=20.6 POW[1]=95.814 POW!0 POW!2 POW!6 "
                    "POW[0]=21.6 POW[1]=100.465 POW!0 POW!2 POW!3 ");
    }

    // ---------------- ROLLER_SH_DIN_3
    {
        tfbus_module_t *m = module(&tfbus_drv_roller_sh_din3, 5);
        for (int c = 0; c < 3; c++) {
            char n[16];
            sprintf(n, "ROL%d", c);
            m->drv->io_new(m, 24, c, n);
            lua_set(m, 24, c, 9, 30000); // OnInit: MaxTime (before bus init -> no reconfigure)
        }
        frames_reset();
        m->drv->init(m);
        check_frames("ROLLER_SH_DIN_3 init == capture (addr 5)",
            "aa05f0080104030016010046 aa05f009011704000001b80bf6 aa05f009011704000201b80bf4 "
            "aa05f009011704000301b80bf5 aa05f009011704000101000044 aa05f009010f0400000100005d "
            "aa05f007011c0200000146 "
            "aa05f0080104030016020045 aa05f009011704000002b80bf5 aa05f009011704000202b80bf7 "
            "aa05f009011704000302b80bf6 aa05f009011704000102000047 aa05f009010f0400010100005c "
            "aa05f007011c0200000245 "
            "aa05f0080104030016030044 aa05f009011704000003b80bf4 aa05f009011704000203b80bf6 "
            "aa05f009011704000303b80bf7 aa05f009011704000103000046 aa05f009010f0400020100005f "
            "aa05f007011c0200000344 ");

        frames_reset();
        lua_set(m, 24, 2, 9, 30000); // after init: reconfigure ch3
        check_frames("ROLLER_SH_DIN_3 reconfigure ch3 == capture",
            "aa05f00c020b020005000b0200060052 aa05f010021704000003b80b17040001030000ff "
            "aa05f009011704000203b80bf6 aa05f009011704000303b80bf7 aa05f0080104030016030044 "
            "aa05f007011c0200000344 ");

        frames_reset();
        lua_exec(m, 24, 2, 10, 1, 41); // SetPosition ch3 41% (docs wire example, addr 7 there)
        check_frames("SetPosition ch3 41% -> SET_POSITION[0,3,41]", "aa05f0080116030000032969 ");

        posts_reset();
        status(m, "04 01 01 02 00 16 03 00 01 64 00 16 03 00 02 00 5a 16 03 00 03 22 5a");
        check_posts("roller first status publishes positions",
                    "ROL0[7]=100 ROL1[7]=0 ROL2[7]=34 ");
        posts_reset();
        status(m, "04 01 01 02 20 16 03 00 01 64 00 16 03 00 02 00 5a 16 03 00 03 21 5a");
        check_posts("roller moving down ch3 -> state/position events",
                    "ROL2[7]=33 ROL2!8 ROL2[0]=2 ROL2[3]=0 ROL2[4]=1 ROL2!0 ROL2!3 ROL2!2 ");
        posts_reset();
        status(m, "04 01 01 02 00 16 03 00 01 64 00 16 03 00 02 00 5a 16 03 00 03 21 5a");
        check_posts("roller stopped -> OnStateChange + OnStop", "ROL2[0]=0 ROL2[3]=0 ROL2[4]=0 ROL2!0 ROL2!4 ");
        posts_reset();
        status(m, "04 01 01 02 10 16 03 00 01 64 00 16 03 00 02 00 5a 16 03 00 03 21 5a");
        check_posts("roller moving up from stop -> OnStart + OnUp",
                    "ROL2[0]=1 ROL2[3]=1 ROL2[4]=0 ROL2!0 ROL2!3 ROL2!1 ");
        posts_reset();
        status(m, "04 01 01 02 20 16 03 00 01 64 00 16 03 00 02 00 5a 16 03 00 03 21 5a");
        check_posts("roller reversing up -> down: OnDown without OnStart / OnStop",
                    "ROL2[0]=2 ROL2[3]=0 ROL2[4]=1 ROL2!0 ROL2!2 ");
    }

    // ---------------- ROLLER_SH_DIN (single, old firmware)
    {
        tfbus_module_t *m = module(&tfbus_drv_roller_sh_din, 1);
        m->drv->io_new(m, 24, 0, "ROL");
        frames_reset();
        m->drv->init(m);
        check_frames("ROLLER_SH_DIN init == capture (addr 1)", "aa01f00c020b020001000b0200020056 ");
    }

    // ---------------- TOUCH_PANEL_FM_4
    {
        tfbus_module_t *m = module(&tfbus_drv_touch_panel_fm4, 0x0e);
        for (int b = 0; b < 4; b++) {
            char n[16];
            sprintf(n, "BUT%d", b);
            m->drv->io_new(m, 7, b, n);
        }
        m->drv->io_new(m, 20, 0, "TEMP");
        m->drv->io_new(m, 21, 0, "LIGHT");
        // sensor settings of the captured project: temperature 0.2 / 1000 ms, light 1.0 / 1000 ms
        lua_set(m, 20, 0, 1, 0.2);
        lua_set(m, 20, 0, 2, 1000);
        lua_set(m, 21, 0, 1, 1.0);
        lua_set(m, 21, 0, 2, 1000);
        frames_reset();
        m->drv->init(m);
        check_frames("TOUCH_PANEL_FM_4 init == capture (addr 0x0e)",
            "aa0ef008010103000100005e aa0ef009010f04000000000057 aa0ef008010103000200005d "
            "aa0ef009010f04000100000056 aa0ef008010103000400005b aa0ef009010f04000200000055 "
            "aa0ef0080101030008000057 aa0ef009010f04000300000054 aa0ef00901000400070102005c "
            "aa0ef00901000400070a020057 aa0ef0090100040008010a005b aa0ef00901000400080a0a0050 "
            "aa0ef006010301010151 ");

        lua_set(m, 20, 0, 1, 0.1); // back to the default Threshold after the captured project's 0.2
        posts_reset();
        status(m, "02 06 01 01 00 02 02 10 6c 09");      // temp 24.12
        status(m, "02 06 01 01 00 08 02 10 0e 00");      // VAL 14 = btn 2, event 0 (OnChange)
        status(m, "02 06 01 01 00 08 02 10 0f 00");      // VAL 15 = btn 2, event 1 (OnSwitchOn)
        status(m, "02 06 01 01 00 02 02 10 76 09");      // temp 24.22 (+0.10 >= threshold)
        check_posts("touch panel temp + button events",
                    "TEMP[0]=24.12 BUT2!0 BUT2[0]=1 BUT2!1 TEMP[0]=24.22 TEMP!0 TEMP!1 ");
        posts_reset();
        status(m, "02 06 01 01 00 08 02 10 11 00"); // VAL 17 = btn 2, event 3 (OnShortPress)
        status(m, "02 06 01 01 00 08 02 10 12 00"); // VAL 18 = btn 2, event 4 (OnLongPress)
        status(m, "02 06 01 01 00 08 02 10 13 00"); // VAL 19 = btn 2, event 5 (OnHold)
        status(m, "02 06 01 01 00 08 02 10 14 00"); // VAL 20 = btn 2, event 6 (OnClick)
        check_posts("touch panel press events passed through, Value unchanged",
                    "BUT2!3 BUT2!4 BUT2!5 BUT2!6 ");
    }

    // ---------------- SMART_PANEL_FM_4
    {
        tfbus_module_t *m = module(&tfbus_drv_smart_panel_fm4, 0x12);
        m->drv->io_new(m, 30, 2, "PB2");
        static const char *icons[4] = {"up", "down", "left", "right"}; // PAN7540:set(4..7, ...)
        for (int i = 0; i < 4; i++) {
            lua_set_str(m, 29, 0, 4 + i, icons[i]);
        }
        // sensor settings of the captured project: temperature 0.2 / 1000 ms, light 1.0 / 1000 ms
        lua_set(m, 20, 0, 1, 0.2);
        lua_set(m, 20, 0, 2, 1000);
        lua_set(m, 21, 0, 1, 1.0);
        lua_set(m, 21, 0, 2, 1000);
        frames_reset();
        m->drv->init(m);
        // Every TX frame to addr 0x12 in clu firmware/tfbus_capture_20261014_171505.log, as
        // "type:payload" with trailing zero padding trimmed. The 8 gesture-icon blocks are cleaned:
        // the real CLU reuses its buffer and leaks bytes of earlier names into the padding.
        static const char *want =
            "17:010000 30:000a0000 30:00000000 30:00010000 17:020000 30:010a0000 30:01000000 30:01010000 17:0"
            "40000 30:020a0000 30:02000000 30:02010000 17:080000 30:030a0000 30:03000000 30:03010000 17:10000"
            "0 30:040a0000 30:04000000 30:04010000 17:200000 30:050a0000 30:05000000 30:05010000 17:400000 30"
            ":060a0000 30:06000000 30:06010000 17:800000 30:070a0000 30:07000000 30:07010000 17:000100 30:080"
            "a0000 30:08000000 30:08010000 17:000200 30:090a0000 30:09000000 30:09010000 17:000400 30:0a0a000"
            "0 30:0a000000 30:0a010000 17:000800 30:0b0a0000 30:0b000000 30:0b010000 17:001000 30:0c0a0000 30"
            ":0c000000 30:0c010000 17:002000 30:0d0a0000 30:0d000000 30:0d010000 17:004000 30:0e0a0000 30:0e0"
            "00000 30:0e010000 17:008000 30:0f0a0000 30:0f000000 30:0f010000 30:00047570 30:0005646f776e 30:0"
            "0026c656674 30:00037269676874 31:01050000 31:02881300 31:0c010000 31:0d030000 31:0e020000 31:100"
            "10000 31:11000000 31:14010000 31:15010000 31:16010000 16:00010200 16:000a0200 16:01010a00 16:010"
            "a0a00 31:12010000 31:12010100 31:12010301 31:12010401 31:12010302 31:12010402 31:12010303 31:120"
            "10403 31:12010304 31:12010404 31:12020000 31:12020100 31:12020301 31:12020401 31:12020302 31:120"
            "20402 31:12020303 31:12020403 31:12020304 31:12020404 31:12030000 31:12030100 31:12030301 31:120"
            "30401 31:12030302 31:12030402 31:12030303 31:12030403 31:12030304 31:12030404 31:12040000 31:120"
            "40100 31:12040301 31:12040401 31:12040302 31:12040402 31:12040303 31:12040403 31:12040304 31:120"
            "40404 31:12040000 31:12040100 31:12040401 31:12040301 31:1a0c0200 31:12040601 31:12040402 31:120"
            "40302 31:1a0d0200 31:12040602 31:12040403 31:12040303 31:1a0e0200 31:12040603 31:12040404 31:120"
            "40304 31:1a0f0200 31:12040604 31:12030000 31:12030100 31:12030401 31:12030301 31:1a080200 31:120"
            "30601 31:12030402 31:12030302 31:1a090200 31:12030602 31:12030403 31:12030303 31:1a0a0200 31:120"
            "30603 31:12030404 31:12030304 31:1a0b0200 31:12030604 31:12020000 31:12020100 31:12020401 31:120"
            "20301 31:1a040200 31:12020601 31:12020402 31:12020302 31:1a050200 31:12020602 31:12020403 31:120"
            "20303 31:1a060200 31:12020603 31:12020404 31:12020304 31:1a070200 31:12020604 31:12010000 31:120"
            "10100 31:12010401 31:12010301 31:1a000200 31:12010601 31:12010402 31:12010302 31:1a010200 31:120"
            "10602 31:12010403 31:12010303 31:1a020200 31:12010603 31:12010404 31:12010304 31:1a030200 31:120"
            "10604 16:010a0a00 16:000a0200 31:01050000 31:02881300 30:00037269676874 30:0005646f776e 30:00026"
            "c656674 30:00047570 31:0d030000 31:0e020000 31:0c010000 31:10000000 31:11000000 31:14010000 31:1"
            "5010000 31:16010000 17:008000 30:0f0a0000 30:0f000000 30:0f010000 17:004000 30:0e0a0000 30:0e000"
            "000 30:0e010000 17:002000 30:0d0a0000 30:0d000000 30:0d010000 17:001000 30:0c0a0000 30:0c000000 "
            "30:0c010000 17:000800 30:0b0a0000 30:0b000000 30:0b010000 17:000400 30:0a0a0000 30:0a000000 30:0"
            "a010000 17:000200 30:090a0000 30:09000000 30:09010000 17:000100 30:080a0000 30:08000000 30:08010"
            "000 17:800000 30:070a0000 30:07000000 30:07010000 17:400000 30:060a0000 30:06000000 30:06010000 "
            "17:200000 30:050a0000 30:05000000 30:05010000 17:100000 30:040a0000 30:04000000 30:04010000 17:0"
            "80000 30:030a0000 30:03000000 30:03010000 17:040000 30:020a0000 30:02000000 30:02010000 17:02000"
            "0 30:010a0000 30:01000000 30:01010000 17:010000 18:000002 30:000a0000 30:00000000 30:00010000 ";
        char got[sizeof s_frames];
        frames_tokens(got, sizeof got);
        check("SMART_PANEL init == capture (275 frames, addr 0x12)", strcmp(got, want) == 0);
        if (strcmp(got, want) != 0) {
            size_t i = 0;
            while (got[i] && got[i] == want[i]) i++;
            printf("  first diff at %zu\n  got  %.80s\n  want %.80s\n", i, got + i, want + i);
        }

        // PANEL_PAGE texts at runtime == real CLU (bench capture 2026-11-26): header + text
        frames_reset();
        lua_set_str(m, 19, 0, 1, "Strona1");  // PageName, page 1
        lua_set_str(m, 19, 1, 4, "Beta");     // Object_1_Name, page 2
        lua_set_str(m, 19, 1, 6, "Gamma");    // Object_2_Name, page 2 (field 04 slot 02: inferred)
        lua_set_str(m, 19, 0, 1, "Strona1234567890ABCD"); // longer than 18: cut
        {
            char got_pages[512];
            frames_tokens(got_pages, sizeof got_pages);
            check("PANEL_PAGE texts -> 0x31 [12, p, field, slot, text]",
                  strcmp(got_pages, "31:120101005374726f6e6131 31:1202040142657461 31:1202040247616d6d61 "
                                    "31:120101005374726f6e61313233343536373839304142 ") == 0);
            if (strcmp(got_pages, "31:120101005374726f6e6131 31:1202040142657461 31:1202040247616d6d61 "
                                  "31:120101005374726f6e61313233343536373839304142 ") != 0) {
                printf("  got  %s\n", got_pages);
            }
        }

        frames_reset();
        lua_set(m, 29, 0, 11, 3000); // runtime ProximityTimeout -> TFBUS_CMD 0x02
        check("SMART_PANEL runtime set(11, 3000) -> 0x31 [02 b8 0b]",
              strncmp(s_frames, "aa123102b80b", 12) == 0 && strlen(s_frames) == 26 * 2 + 1);

        // Button 3 (ch 2, bit 0x04): Value from the state frame [changed, values, temp, ...],
        // events derived by the CLU
        static const char *pressed = "04 00 04 00 e6 00 00 00 00 00 00 00 00";
        static const char *released = "04 00 00 00 e6 00 00 00 00 00 00 00 00";
        posts_reset();
        s_now_us = 20000000;
        status(m, pressed);
        s_now_us += 200000;
        status(m, released);
        check_posts("SMART_PANEL monostable click", "PB2[0]=1 PB2!0 PB2!1 PB2[0]=0 PB2!0 PB2!2 PB2!6 ");
        posts_reset();
        status(m, pressed);
        s_now_us += 800000;
        status(m, released); // 0.8 s: past click, before HoldDelay
        check_posts("SMART_PANEL 0.8 s press -> OnShortPress",
                    "PB2[0]=1 PB2!0 PB2!1 PB2[0]=0 PB2!0 PB2!2 PB2!3 ");
        posts_reset();
        status(m, "00 00 04 00 e6 00 00 00 00 00 00 00 00");
        check_posts("SMART_PANEL Value bit without its changed bit: ignored", "");
        posts_reset();
        status(m, pressed);
        s_now_us += 1000000;
        status(m, ""); // bare ACK: HoldDelay (1000 ms) reached
        s_now_us += 100000;
        status(m, ""); // HoldInterval (100 ms)
        s_now_us += 1500000;
        status(m, released); // 2.6 s
        check_posts("SMART_PANEL hold: OnHold at HoldDelay and HoldInterval, then OnLongPress",
                    "PB2[0]=1 PB2!0 PB2!1 PB2!5 PB2!5 PB2[0]=0 PB2!0 PB2!2 PB2!4 ");
        posts_reset();
        status(m, "03 06 01 01 00 07 02 10 d7 00 08 02 10 12 00"); // touch-panel style event record
        check_posts("SMART_PANEL TLV button event record: ignored", "");

        // CLU_TFBUS_SMART_PANEL_MULTI_PRESS 3 (stub): 3+ monostable buttons of a page held -> only its first
        // button (page 2: buttons 4..7, bits 0x00f0). Own module: buttons of the test above stay apart.
        {
            tfbus_module_t *palm_panel = module(&tfbus_drv_smart_panel_fm4, 0x1e);
            static const char *names[] = {"P4", "P5", "P6", "P7"};
            for (int i = 0; i < 4; i++) {
                palm_panel->drv->io_new(palm_panel, 30, 4 + i, names[i]);
            }
            posts_reset();
            status(palm_panel, "f0 00 f0 00 00 00 00 00 00 00 00 00 00");
            s_now_us += 200000;
            status(palm_panel, "f0 00 00 00 00 00 00 00 00 00 00 00 00");
            check_posts("SMART_PANEL 4 buttons at once -> first button of the page clicked",
                        "P4[0]=1 P4!0 P4!1 P4[0]=0 P4!0 P4!2 P4!6 ");
            posts_reset();
            status(palm_panel, "20 00 20 00 00 00 00 00 00 00 00 00 00"); // P5 first
            status(palm_panel, "d0 00 d0 00 00 00 00 00 00 00 00 00 00"); // then P4, P6, P7
            status(palm_panel, "30 00 00 00 00 00 00 00 00 00 00 00 00"); // P4, P5 up, P6 P7 held
            s_now_us += 200000;
            status(palm_panel, "c0 00 00 00 00 00 00 00 00 00 00 00 00");
            check_posts("SMART_PANEL multi-press after one button: it is released without a click",
                        "P5[0]=1 P5!0 P5!1 P4[0]=1 P4!0 P4!1 P5[0]=0 P5!0 P5!2 P4[0]=0 P4!0 P4!2 P4!6 ");
            posts_reset();
            status(palm_panel, "60 00 60 00 00 00 00 00 00 00 00 00 00");
            status(palm_panel, "60 00 00 00 00 00 00 00 00 00 00 00 00");
            check_posts("SMART_PANEL 2 buttons at once: both reported",
                        "P5[0]=1 P5!0 P5!1 P6[0]=1 P6!0 P6!1 P5[0]=0 P5!0 P5!2 P5!6 P6[0]=0 P6!0 P6!2 P6!6 ");
            posts_reset();
            status(palm_panel, "e0 00 e0 00 00 00 00 00 00 00 00 00 00"); // P5, P6, P7: P4 reported
            s_now_us += 1000000;
            status(palm_panel, ""); // bare ACK: HoldDelay (1000 ms) reached
            s_now_us += 100000;
            status(palm_panel, ""); // HoldInterval (100 ms)
            s_now_us += 100000;
            status(palm_panel, "e0 00 00 00 00 00 00 00 00 00 00 00 00"); // 1.2 s
            check_posts("SMART_PANEL multi-press held: OnHold / OnShortPress on the first button only",
                        "P4[0]=1 P4!0 P4!1 P4!5 P4!5 P4[0]=0 P4!0 P4!2 P4!3 ");
            palm_panel->drv->io_new(palm_panel, 29, 0, "PALMPAN");
            posts_reset();
            status(palm_panel, "e0 00 e0 00 00 00 00 00 00 00 01 00 00"); // multi-press + proximity
            status(palm_panel, "00 00 00 00 00 00 00 00 00 00 08 00 00"); // held, gesture left
            status(palm_panel, "e0 00 00 00 00 00 00 00 00 00 02 00 00"); // release + gesture up
            status(palm_panel, "00 00 00 00 00 00 00 00 00 00 01 00 00"); // proximity after it
            check_posts("SMART_PANEL multi-press: PANEL gesture / proximity dropped until its release",
                        "P4[0]=1 P4!0 P4!1 P4[0]=0 P4!0 P4!2 P4!6 PALMPAN!4 ");
            lua_set(palm_panel, 30, 6, 1, 1); // P6 Mode bistable: not counted
            posts_reset();
            status(palm_panel, "70 00 70 00 00 00 00 00 00 00 00 00 00");
            check_posts("SMART_PANEL 2 monostable + 1 bistable at once: all reported",
                        "P4[0]=1 P4!0 P4!1 P5[0]=1 P5!0 P5!1 P6[0]=1 P6!0 P6!1 ");
        }

        // Palm thresholds 2 / 4 / -1 and PALM_BUTTON1 (button 1 for a palm on any page)
        {
            tfbus_module_t *palm_panel = module(&tfbus_drv_smart_panel_fm4, 0x1d);
            static const char *names[] = {"Q0", "Q4", "Q5", "Q6", "Q7"};
            static const int channels[] = {0, 4, 5, 6, 7};
            for (int i = 0; i < 5; i++) {
                palm_panel->drv->io_new(palm_panel, 30, channels[i], names[i]);
            }
            static const char *two_down = "30 00 30 00 00 00 00 00 00 00 00 00 00";  // Q4, Q5
            static const char *two_up = "30 00 00 00 00 00 00 00 00 00 00 00 00";
            static const char *three_down = "70 00 70 00 00 00 00 00 00 00 00 00 00"; // Q4, Q5, Q6
            static const char *three_up = "70 00 00 00 00 00 00 00 00 00 00 00 00";
            static const char *four_down = "f0 00 f0 00 00 00 00 00 00 00 00 00 00";
            static const char *four_up = "f0 00 00 00 00 00 00 00 00 00 00 00 00";

            s_palm_min_buttons = 2;
            posts_reset();
            status(palm_panel, two_down);
            status(palm_panel, two_up);
            check_posts("SMART_PANEL palm threshold 2: 2 buttons -> first of the page",
                        "Q4[0]=1 Q4!0 Q4!1 Q4[0]=0 Q4!0 Q4!2 Q4!6 ");

            s_palm_min_buttons = 4;
            posts_reset();
            status(palm_panel, three_down);
            status(palm_panel, three_up);
            check_posts("SMART_PANEL palm threshold 4: 3 buttons all reported",
                        "Q4[0]=1 Q4!0 Q4!1 Q5[0]=1 Q5!0 Q5!1 Q6[0]=1 Q6!0 Q6!1 "
                        "Q4[0]=0 Q4!0 Q4!2 Q4!6 Q5[0]=0 Q5!0 Q5!2 Q5!6 Q6[0]=0 Q6!0 Q6!2 Q6!6 ");
            posts_reset();
            status(palm_panel, four_down);
            status(palm_panel, four_up);
            check_posts("SMART_PANEL palm threshold 4: 4 buttons -> first of the page",
                        "Q4[0]=1 Q4!0 Q4!1 Q4[0]=0 Q4!0 Q4!2 Q4!6 ");

            s_palm_min_buttons = -1;
            posts_reset();
            status(palm_panel, two_down);
            status(palm_panel, two_up);
            check_posts("SMART_PANEL palm off: every button reported",
                        "Q4[0]=1 Q4!0 Q4!1 Q5[0]=1 Q5!0 Q5!1 Q4[0]=0 Q4!0 Q4!2 Q4!6 Q5[0]=0 Q5!0 Q5!2 Q5!6 ");

            s_palm_min_buttons = 3;
            s_palm_to_button1 = true;
            posts_reset();
            status(palm_panel, four_down); // palm on page 2
            status(palm_panel, four_up);
            check_posts("SMART_PANEL PALM_BUTTON1: palm on page 2 -> button 1",
                        "Q0[0]=1 Q0!0 Q0!1 Q0[0]=0 Q0!0 Q0!2 Q0!6 ");
            posts_reset();
            status(palm_panel, "01 00 01 00 00 00 00 00 00 00 00 00 00"); // button 1 touched itself
            status(palm_panel, four_down);
            status(palm_panel, four_up);     // palm gone, button 1 still held
            s_now_us += 200000;
            status(palm_panel, "01 00 00 00 00 00 00 00 00 00 00 00 00");
            check_posts("SMART_PANEL PALM_BUTTON1: button 1 held through a palm on page 2: one press",
                        "Q0[0]=1 Q0!0 Q0!1 Q0[0]=0 Q0!0 Q0!2 Q0!6 ");
            s_palm_to_button1 = false;
        }

        // ext byte (10), frames of a real panel; events as the real CLU fired them. The frames
        // above already carried 23.0 C: PT gets it when declared, the same first frame posts nothing.
        posts_reset();
        m->drv->io_new(m, 29, 0, "PAN");
        m->drv->io_new(m, 20, 0, "PT");
        status(m, "00 00 00 00 e6 00 14 00 00 00 00 cc 01");
        status(m, "00 00 00 00 00 00 00 00 00 00 80 00 00"); // display off
        status(m, "01 00 00 00 00 00 00 00 00 00 80 00 00"); // display on (byte 0 is not a button)
        status(m, "00 00 00 00 e6 00 14 00 00 00 01 cc 01"); // proximity
        status(m, "00 00 00 00 e6 00 14 00 00 00 02 cc 01"); // up
        status(m, "00 00 00 00 e6 00 14 00 00 00 04 cc 01"); // down
        status(m, "00 00 00 00 e6 00 14 00 00 00 08 cc 01"); // left
        status(m, "00 00 00 00 e6 00 14 00 00 00 10 cc 01"); // right
        status(m, "00 00 00 00 e6 00 14 00 00 00 00 cc 01");
        check_posts("SMART_PANEL ext: display off / on, proximity, gestures; display records keep temperature",
                    "PT[0]=23 PAN!7 PAN!6 PAN!4 PAN!0 PAN!1 PAN!2 PAN!3 ");

        // light: bytes 6-7, 0.1 % (real CLU: 19 -> 1.9 %, 583 -> 58.3 %), Threshold 0.5 %. Own module:
        // the synthetic frames of the tests below carry light 0.
        {
            tfbus_module_t *light_panel = module(&tfbus_drv_smart_panel_fm4, 0x1f);
            light_panel->drv->io_new(light_panel, 21, 0, "PL");
            posts_reset();
            status(light_panel, "00 00 00 00 e6 00 13 00 00 00 00 cc 01");
            status(light_panel, "00 00 00 00 e6 00 15 00 00 00 00 cc 01"); // +0.2 %: below Threshold
            status(light_panel, "00 00 00 00 e6 00 47 02 00 00 00 cc 01");
            status(light_panel, "00 00 00 00 00 00 00 00 00 00 80 00 00"); // display off: light untouched
            check_posts("SMART_PANEL light from the state frame", "PL[0]=1.9 PL[0]=2.1 PL[0]=58.3 PL!0 PL!1 ");
        }
        frames_reset();
        lua_exec(m, 30, 2, 1, 0, 0); // LedSwitchOn button 3
        check_frames("SMART_PANEL LedSwitchOn btn3 -> LED_CMD[04,00,02]", "aa1218040002a6 ");

        // PANEL freedraw methods -> TFBUS_CMD sub-cmd
        static const struct { int idx; const char *pfx; } draw[] = {
            {2, "aa123104"}, {7, "aa123109"}, {29, "aa123119"}, {0, "aa123100"}, {1, "aa12310300000000"}};
        for (size_t i = 0; i < sizeof draw / sizeof draw[0]; i++) {
            frames_reset();
            lua_exec(m, 29, 0, draw[i].idx, 0, 0);
            char name[64];
            snprintf(name, sizeof name, "SMART_PANEL execute(%d) -> %s", draw[i].idx, draw[i].pfx);
            check(name, strncmp(s_frames, draw[i].pfx, strlen(draw[i].pfx)) == 0 && !strchr(s_frames, ' ')[1]);
        }

        // Mode goes to the panel, which toggles Value itself; no LED_CMD from the CLU (real CLU capture)
        frames_reset();
        lua_set(m, 30, 2, 1, 1); // Mode = Bistable
        check_frames("SMART_PANEL SetMode(1) -> class 0x17 [04 00 01]", "aa1217040001aa ");
        posts_reset();
        frames_reset();
        status(m, pressed);
        s_now_us += 2000000;
        status(m, "");
        check_posts("SMART_PANEL bistable ON: Value + events, no hold", "PB2[0]=1 PB2!0 PB2!1 ");
        check_frames("SMART_PANEL bistable: no LED_CMD from the CLU", "");
        posts_reset();
        s_now_us += 5000000;
        status(m, released);
        check_posts("SMART_PANEL bistable OFF: no click / long press", "PB2[0]=0 PB2!0 PB2!2 ");
        lua_set(m, 30, 2, 1, 0);
    }

    // ---------------- IO_MODULE_DIN_8: hold / short / long, HoldDelay, re-init, value edge cases
    {
        tfbus_module_t *m = module(&tfbus_drv_io_module_din8, 3);
        m->drv->io_new(m, 3, 0, "BTN");
        m->drv->io_new(m, 3, 1, "BTN1");
        m->drv->io_new(m, 4, 0, "OUT");
        frames_reset();
        m->drv->init(m);
        status(m, "03 00 01 01 00 01 01 01 00 02 02 10 6c 09");
        posts_reset();
        s_now_us = 10000000;
        status(m, "03 00 01 01 01 01 01 01 00 02 02 10 6c 09"); // press
        s_now_us += 400000;
        status(m, "03 00 01 01 01 01 01 01 00 02 02 10 6c 09"); // 400 ms: before HoldDelay
        s_now_us += 100000;
        status(m, "03 00 01 01 01 01 01 01 00 02 02 10 6c 09"); // 500 ms: first OnHold
        s_now_us += 50000;
        status(m, "03 00 01 01 01 01 01 01 00 02 02 10 6c 09"); // 550 ms: within HoldInterval
        s_now_us += 50000;
        status(m, "03 00 01 01 01 01 01 01 00 02 02 10 6c 09"); // 600 ms: second OnHold
        s_now_us += 400000;
        status(m, "03 00 01 01 00 01 01 01 00 02 02 10 6c 09"); // release at 1000 ms
        check_posts("DIN hold: OnHold at HoldDelay then every HoldInterval, release -> OnShortPress",
                    "BTN[0]=1 BTN!0 BTN!1 BTN!5 BTN!5 BTN[0]=0 BTN!0 BTN!2 BTN!3 ");

        posts_reset();
        status(m, "03 00 01 01 01 01 01 01 00 02 02 10 6c 09");
        s_now_us += 2500000;
        status(m, "03 00 01 01 00 01 01 01 00 02 02 10 6c 09");
        check("DIN 2.5 s press -> OnLongPress", strstr(s_posts, "BTN!4 ") != NULL &&
                                                    strstr(s_posts, "BTN!3 ") == NULL);

        lua_set(m, 3, 0, 2, 1000); // HoldDelay = 1000 ms
        posts_reset();
        status(m, "03 00 01 01 01 01 01 01 00 02 02 10 6c 09");
        s_now_us += 900000;
        status(m, "03 00 01 01 01 01 01 01 00 02 02 10 6c 09");
        check("DIN HoldDelay=1000: no OnHold at 900 ms", strstr(s_posts, "!5") == NULL);
        s_now_us += 100000;
        status(m, "03 00 01 01 01 01 01 01 00 02 02 10 6c 09");
        check("DIN HoldDelay=1000: OnHold at 1000 ms", strstr(s_posts, "BTN!5 ") != NULL);
        status(m, "03 00 01 01 00 01 01 01 00 02 02 10 6c 09");

        posts_reset();
        status(m, "03 00 01 01 02 01 01 01 00 02 02 10 6c 09"); // undeclared-bit / other channel
        check("DIN ch1 edge reported under its own name", strncmp(s_posts, "BTN1[0]=1 BTN1!0 BTN1!1", 23) == 0);
        status(m, "03 00 01 01 00 01 01 01 00 02 02 10 6c 09");

        frames_reset();
        lua_exec(m, 4, 0, 1, 1, 2000); // SwitchOn(2000) while off -> on, revert to off
        lua_exec(m, 4, 1, 1, 1, 0);    // (ch1 has no object; still drives the output)
        frames_reset();
        // re-addressing (bus restart) re-applies the requested outputs instead of all-off
        m->drv->init(m);
        check("re-init keeps requested outputs ON (ch0, ch1)",
              strncmp(s_frames, "aa03f006010801010157 aa03f009010f0400000100005b aa03f006010801010254 ", 69) == 0);
        timers_advance(2000000);

        // timed command that does not change the state starts no timer
        lua_set(m, 4, 0, 0, 1);
        frames_reset();
        {   // SwitchOn(500) while already on (object's stored Value = 1)
            int obj = new_obj();
            tfbus_obj_store(L, obj, 0, 1);
            lua_pushinteger(L, 500);
            m->drv->io_execute(m, L, obj, 4, 0, 1, obj + 1, 1);
            lua_settop(L, obj - 1);
        }
        timers_advance(1000000);
        check_frames("SwitchOn(t) while on: no revert", "aa03f006010801010157 ");

        frames_reset();
        lua_set(m, 4, 0, 0, 0); // numeric 0 is off (Lua truthy)
        check_frames("set(Value, 0) -> DEACTIVATE", "aa03f006010901010156 ");
    }

    // ---------------- RELAY_DIN_4: output status -> DOUT events
    {
        tfbus_module_t *m = module(&tfbus_drv_relay_din4, 4);
        m->drv->io_new(m, 4, 2, "REL2");
        m->drv->init(m);
        posts_reset();
        status(m, "01 01 01 01 00");
        status(m, "01 01 01 01 04");
        status(m, "01 01 01 01 00");
        check_posts("relay status: first silent, then on/off events",
                    "REL2[0]=0 REL2[0]=1 REL2!0 REL2!1 REL2[0]=0 REL2!0 REL2!2 ");
    }

    // ---------------- ROLLER_SH_DIN_3: commands, timed move, block, position clamp
    {
        tfbus_module_t *m = module(&tfbus_drv_roller_sh_din3, 6);
        for (int c = 0; c < 3; c++) {
            char n[16];
            sprintf(n, "R%d", c);
            m->drv->io_new(m, 24, c, n);
        }
        m->drv->init(m);
        status(m, "04 01 01 02 00 16 03 00 01 32 00 16 03 00 02 32 00 16 03 00 03 32 00");

        frames_reset();
        lua_exec(m, 24, 0, 0, 0, 0); // MoveUp ch1
        lua_exec(m, 24, 1, 1, 0, 0); // MoveDown ch2
        lua_exec(m, 24, 2, 3, 0, 0); // Stop ch3 (docs example: DEACTIVATE 0x30)
        check_frames("roller up ch1 / down ch2 / stop ch3 bitmasks",
                     "aa06f006010801010152 aa06f00601080101085b aa06f006010901013062 ");

        frames_reset();
        lua_exec(m, 24, 0, 0, 1, 5000); // MoveUp(5000)
        timers_advance(4999000);
        check_frames("roller MoveUp(5000): no stop before expiry", "aa06f006010801010152 ");
        frames_reset();
        timers_advance(1000);
        check_frames("roller MoveUp(5000): DEACTIVATE at expiry", "aa06f006010901010351 ");

        // stop fired but still queued for the bus task when a new move starts: dropped
        lua_exec(m, 24, 0, 0, 1, 1000); // MoveUp(1000)
        timers_fire(1000000);
        lua_exec(m, 24, 0, 6, 0, 0);    // HoldDown (untimed)
        frames_reset();
        run_deferred();
        check_frames("roller stale deferred stop dropped after newer move", "");

        // stop dropped by a full defer queue: the overdue scan stops the channel by deadline
        lua_exec(m, 24, 0, 0, 1, 1000); // MoveUp(1000)
        s_defer_full = true;
        frames_reset();
        timers_advance(1000000);
        s_defer_full = false;
        check_frames("roller stop dropped with a full defer queue", "");
        m->drv->overdue(m);
        check_frames("roller overdue: dropped stop sent by deadline", "aa06f006010901010351 ");
        frames_reset();
        m->drv->overdue(m);
        check_frames("roller overdue: runs once", "");

        // moving (status says up on the active channel) -> MoveUp again stops
        status(m, "04 01 01 02 10 16 03 00 01 32 00 16 03 00 02 32 00 16 03 00 03 32 00");
        frames_reset();
        lua_exec(m, 24, 0, 0, 0, 0);
        check_frames("roller MoveUp while moving -> stop", "aa06f006010901010351 ");
        status(m, "04 01 01 02 00 16 03 00 01 32 00 16 03 00 02 32 00 16 03 00 03 32 00");

        frames_reset();
        posts_reset();
        lua_exec(m, 24, 1, 13, 1, 1); // SetRollerBlocked(1) ch2
        lua_exec(m, 24, 1, 1, 0, 0);  // MoveDown ignored
        lua_exec(m, 24, 1, 10, 1, 50); // SetPosition ignored
        check_frames("roller blocked: stop, then moves ignored", "aa06f006010901010c5e ");
        check_posts("roller blocked -> State 3", "R1[0]=3 ");
        lua_exec(m, 24, 1, 13, 1, 0);
        frames_reset();
        lua_exec(m, 24, 1, 1, 0, 0);
        check_frames("roller unblocked: MoveDown works", "aa06f00601080101085b ");

        frames_reset();
        lua_exec(m, 24, 0, 10, 1, 150);
        check_frames("roller SetPosition clamps to 100", "aa06f0080116030000016425 ");

        int nt = s_ntimers;
        m->drv->io_new(m, 24, 0, "R0b"); // same channel declared again (e.g. via req:)
        check("roller channel redeclared: no new esp_timer", s_ntimers == nt);

        lua_exec(m, 24, 2, 0, 1, 3000); // MoveUp(3000) pending at reload
        frames_reset();
        reset_module(m);
        timers_advance(5000000);
        check_frames("roller deinit: pending stop never fires", "");
    }

    // ---------------- TOUCH_PANEL_FM_4: LED, buzzer, sensor thresholds / range
    {
        tfbus_module_t *m = module(&tfbus_drv_touch_panel_fm4, 0x0f);
        m->drv->io_new(m, 7, 1, "B1");
        m->drv->io_new(m, 20, 0, "T");
        m->drv->init(m);
        frames_reset();
        lua_exec(m, 7, 1, 1, 0, 0);
        lua_exec(m, 7, 1, 2, 0, 0);
        check_frames("touch panel LedSwitchOn/Off btn1", "aa0ff008010103000201005d aa0ff008010103000200005c ");
        frames_reset();
        lua_set(m, 29, 0, 13, 0);
        check_frames("touch panel buzzer off (PANEL:set(13, 0))", "aa0ff006010301010051 ");

        frames_reset();
        lua_set(m, 20, 0, 1, 0.5); // Threshold 0.5
        lua_set(m, 20, 0, 4, 30);  // MaxValue 30
        lua_set(m, 21, 0, 2, 1500); // light Sensitivity
        check_frames("touch panel Threshold / Sensitivity -> SENSOR_CONFIG [sensor, ms / 100, Threshold x 10]; MaxValue: nothing",
                     "aa0ff009010004000703050058 aa0ff00901000400080f01005f ");
        posts_reset();
        status(m, "02 06 01 01 00 02 02 10 d0 07"); // 20.00
        status(m, "02 06 01 01 00 02 02 10 fa 07"); // 20.42 (< threshold: value only)
        status(m, "02 06 01 01 00 02 02 10 04 08"); // 20.52 (>= 0.5 from 20.00)
        status(m, "02 06 01 01 00 02 02 10 bc 0b"); // 30.04 out of range
        status(m, "02 06 01 01 00 02 02 10 c6 0b"); // 30.14 still out: no second OnOutOfRange
        check_posts("touch panel temp threshold + out of range",
                    "T[0]=20 T[0]=20.42 T[0]=20.52 T!0 T!1 T[0]=30.04 T!0 T!1 T!3 T[0]=30.14 ");

        posts_reset();
        status(m, "02 06 01 01 00 08 02 10 15 00"); // VAL 21 = btn 3 (not declared)
        status(m, "02 06 01 01 00 08 02 10 09 00"); // VAL 9 = btn 1, event 2 (OnSwitchOff)
        check_posts("touch panel: undeclared button ignored, btn1 off", "B1[0]=0 B1!2 ");
    }

    // ---------------- Lua build limits (same defines as components/lua/CMakeLists.txt)
    {
        char src[1024] = "return ";
        for (int i = 0; i < 100; i++) strcat(src, "(");
        strcat(src, "1");
        for (int i = 0; i < 100; i++) strcat(src, ")");
        check("100 nested parens parse (within LUAI_MAXCCALLS=120)", luaL_loadstring(L, src) == LUA_OK);
        lua_settop(L, 0);
        strcpy(src, "return ");
        for (int i = 0; i < 130; i++) strcat(src, "(");
        strcat(src, "1");
        for (int i = 0; i < 130; i++) strcat(src, ")");
        int st = luaL_loadstring(L, src);
        // 5.3: "chunk has too many C levels"; 5.4+: "C stack overflow" (luaE_checkcstack)
        const char *msg = st != LUA_OK ? lua_tostring(L, -1) : "";
        check("130 nested parens -> Lua error (C levels limit)",
              st != LUA_OK && (strstr(msg, "C levels") || strstr(msg, "C stack overflow")));
        lua_settop(L, 0);
    }

    // ---------------- driver table + queue helpers
    tfbus_drivers_register_all();
    {
        bool distinct = s_nregistered == 10;
        for (int i = 0; i < s_nregistered; i++) {
            for (int j = 0; j < i; j++) {
                distinct = distinct && s_registered[i]->hw_type != s_registered[j]->hw_type;
            }
        }
        check("register_all: 10 drivers, one per hwType", distinct);
    }
    {
        tfbus_module_t *m = module(&tfbus_drv_io_module_din8, 9);
        uint8_t big[40] = {0};
        tfbus_tlv_t rec = {.type = 1, .meta = 0, .len = sizeof big, .data = big};
        frames_reset();
        drv_queue_record(m, 1, 0, big, sizeof big); // does not fit a frame
        drv_queue_records(m, &rec, 1);
        drv_queue_frame(m, 0x30, big, sizeof big);
        s_queue_full = true;
        drv_queue_record(m, 1, 0, big, 1);
        drv_queue_records(m, &(tfbus_tlv_t){.type = 1, .len = 1, .data = big}, 1);
        drv_queue_frame(m, 0x30, big, 1);
        s_queue_full = false;
        check_frames("queue helpers: oversized records / full queue dropped (logged)", "");
    }

    // ---------------- SMART_PANEL_FM_4: state frame before OM.LUA declares the sensors
    {
        // The first poll after addressing comes before OM.LUA runs; a panel that reports the
        // temperature only on change must not leave Value 0 until the next change.
        tfbus_module_t *m = module(&tfbus_drv_smart_panel_fm4, 0x17);
        posts_reset();
        status(m, "00 00 00 00 d5 00 64 00 00 00 00 00 00"); // 21.3 C, light 10.0 %
        check_posts("SMART_PANEL state before the sensors are declared: nothing posted", "");
        m->drv->io_new(m, 20, 0, "EARLYT");
        m->drv->io_new(m, 21, 0, "EARLYL");
        check_posts("SMART_PANEL sensors declared: the earlier values posted, no events",
                    "EARLYT[0]=21.3 EARLYL[0]=10 ");
        posts_reset();
        status(m, "00 00 00 00 d5 00 64 00 00 00 00 00 00");
        status(m, "00 00 00 00 d6 00 64 00 00 00 00 00 00");
        check_posts("SMART_PANEL after declaring: same value nothing, change -> Value + events",
                    "EARLYT[0]=21.4 EARLYT!0 EARLYT!1 ");
    }

    // ---------------- SMART_PANEL_FM_4: runtime features, sensors, freedraw, button LEDs
    {
        tfbus_module_t *m = module(&tfbus_drv_smart_panel_fm4, 0x13);
        m->drv->io_new(m, 30, 0, "PB0");
        m->drv->io_new(m, 20, 0, "TMP");
        m->drv->io_new(m, 21, 0, "LGT");
        m->drv->init(m);

        frames_reset();
        lua_set(m, 19, 0, 1, 5);      // PageName / Object_1_Id: text fields, a number sends an empty text
        lua_set(m, 19, 0, 3, 7);
        check_frames("PANEL_PAGE text fields set to a number: header with empty text",
                     "aa1331120101000000000000000000000000000000000000009a "
                     "aa13311201030100000000000000000000000000000000000099 ");
        frames_reset();
        lua_set(m, 19, 0, 0, 1);      // PageType, DistributedLogicGroup_1: not decoded, not sent
        lua_set(m, 19, 0, 11, 7);     // warned once only
        check_frames("PANEL_PAGE undecoded features: nothing sent", "");
        lua_set_str(m, 29, 0, 4, "up");
        check("PANEL GestureIconUp after init -> DISPLAY_BLOCK [00 04 'up']",
              strncmp(s_frames, "aa133000047570", 14) == 0 && !strchr(s_frames, ' ')[1]);

        // freedraw / beep
        static const struct { int idx; const char *want; } ex[] = {
            {3, "aa13310a0102026869"},     // PrintText(1, 2, "hi", 2)
            {21, "aa13310fd0072c01050000"}, // SetBeep(2000, 300, 5)
        };
        for (int i = 0; i < 2; i++) {
            int obj = new_obj();
            if (ex[i].idx == 3) {
                lua_pushinteger(L, 1), lua_pushinteger(L, 2), lua_pushstring(L, "hi"), lua_pushinteger(L, 2);
            } else {
                lua_pushinteger(L, 2000), lua_pushinteger(L, 300), lua_pushinteger(L, 5);
            }
            frames_reset();
            int r = m->drv->io_execute(m, L, obj, 29, 0, ex[i].idx, obj + 1, lua_gettop(L) - obj);
            lua_settop(L, obj - 1);
            char name[64];
            snprintf(name, sizeof name, "SMART_PANEL execute(%d) -> %s", ex[i].idx, ex[i].want);
            check(name, r == 0 && strncmp(s_frames, ex[i].want, strlen(ex[i].want)) == 0);
        }
        // draw / page methods with numeric arguments -> TFBUS_CMD [sub, one byte per argument]
        static const struct {
            int idx, nargs;
            lua_Number args[5];
            const char *want;
        } draw_args[] = {
            {4, 5, {1, 2, 30, 40, 1}, "aa13310601021e2801"},  // DrawLine
            {5, 3, {5, 6, 1}, "aa1331070506010000"},          // DrawPoint
            {30, 5, {1, 2, 30, 10, 1}, "aa13311b01021e0a01"}, // DrawBox
            {22, 1, {3}, "aa1331100300"},                      // SetPageNr
            {27, 0, {0}, "aa13311700"},                        // SetNextPage
            {28, 0, {0}, "aa13311800"},                        // SetPrevPage
            {20, 5, {0, 8, 3.14159, 2, 1}, "aa13310a000801332e313400"}, // PrintFloat -> PrintText "3.14"
        };
        for (size_t i = 0; i < sizeof draw_args / sizeof draw_args[0]; i++) {
            frames_reset();
            lua_execn(m, 29, 0, draw_args[i].idx, draw_args[i].nargs, draw_args[i].args);
            char name[80];
            snprintf(name, sizeof name, "SMART_PANEL execute(%d) -> %s", draw_args[i].idx, draw_args[i].want);
            check(name, strncmp(s_frames, draw_args[i].want, strlen(draw_args[i].want)) == 0 &&
                            strlen(s_frames) == 2 * 26 + 1);
        }
        {
            int obj = new_obj();
            lua_pushinteger(L, 1), lua_pushinteger(L, 2), lua_pushstring(L, "a.bmp");
            frames_reset();
            m->drv->io_execute(m, L, obj, 29, 0, 6, obj + 1, 3);
            lua_settop(L, obj - 1);
            check("SMART_PANEL DrawIcon(1, 2, \"a.bmp\") -> 0x08 [x y filename]",
                  strncmp(s_frames, "aa133108" "0102" "612e626d70000000", 28) == 0);
        }
        frames_reset();
        lua_exec(m, 29, 0, 3, 0, 0);  // PrintText(): x 0, y 0, font 1, no text
        lua_exec(m, 29, 0, 21, 0, 0); // SetBeep(): 1000 Hz, 100 ms, volume 8
        lua_exec(m, 29, 0, 99, 0, 0); // unknown: logged only
        check("SMART_PANEL PrintText() / SetBeep() defaults, unknown method sends nothing",
              strncmp(s_frames, "aa13310a000001000000", 20) == 0 &&
                  strstr(s_frames, " aa13310fe803640008000000") && strlen(s_frames) == 2 * (2 * 26 + 1)); // TFBUS_CMD frames are padded to 26 bytes

        // button LEDs
        frames_reset();
        lua_exec(m, 30, 0, 0, 0, 0);  // ShowOK
        lua_exec(m, 30, 0, 2, 0, 0);  // LedSwitchOff
        lua_exec(m, 30, 0, 9, 0, 0);  // not decoded
        check("SMART_PANEL button ShowOK / LedSwitchOff, unknown method sends nothing",
              strncmp(s_frames, "aa131801000", 11) == 0 && strstr(s_frames, " aa1318010004") &&
                  strlen(s_frames) == 2 * 2 * 7 + 2);
        // OM passes the XML `set` attribute (the LED_CMD byte): ShowError execute(0, 1),
        // RedLedSwitchOn execute(2, 16), LedSwitchOff execute(2, 4); an unknown byte sends nothing
        frames_reset();
        lua_exec(m, 30, 0, 0, 1, 1);
        lua_exec(m, 30, 0, 2, 1, 16);
        lua_exec(m, 30, 0, 2, 1, 4);
        lua_exec(m, 30, 0, 2, 1, 3);
        check("SMART_PANEL button LED_CMD from the argument (ShowError, RedLedSwitchOn, LedSwitchOff)",
              strncmp(s_frames, "aa1318010001", 12) == 0 && strstr(s_frames, " aa1318010010") &&
                  strstr(s_frames, " aa1318010004") && strlen(s_frames) == 3 * (2 * 7 + 1));

        // SetLabel(text): Label (feature 4) cut to 15 characters, DISPLAY_BLOCK [button, 0x0a, text]
        frames_reset();
        {
            int obj = new_obj();
            lua_pushstring(L, "Kitchen light 12345");
            m->drv->io_execute(m, L, obj, 30, 0, 3, obj + 1, 1);
            lua_getfield(L, obj, "_f");
            lua_rawgeti(L, -1, 4);
            check("SMART_PANEL SetLabel -> Label feature + DISPLAY_BLOCK 0x0a",
                  !strcmp(lua_tostring(L, -1), "Kitchen light 1") &&
                      strncmp(s_frames, "aa1330000a4b69746368656e206c696768742031000000000000", 50) == 0 &&
                      strlen(s_frames) == 2 * (3 + 22 + 1) + 1); // header, 22-byte block, CRC
            lua_settop(L, obj - 1);
        }
        // SetIconA / SetIconB(file name): IconA / IconB (features 5 / 6), DISPLAY_BLOCK [button, 0x00 / 0x01, name]
        frames_reset();
        {
            int obj = new_obj();
            lua_pushstring(L, "mouse");
            m->drv->io_execute(m, L, obj, 30, 0, 4, obj + 1, 1);
            lua_settop(L, obj); // io_execute leaves the argument's string conversion on the stack
            lua_pushstring(L, "~mouse");
            m->drv->io_execute(m, L, obj, 30, 0, 5, obj + 1, 1);
            lua_settop(L, obj);
            lua_getfield(L, obj, "_f");
            lua_rawgeti(L, -1, 5);
            lua_rawgeti(L, -2, 6);
            check("SMART_PANEL SetIconA / SetIconB -> IconA / IconB features + DISPLAY_BLOCK 0x00 / 0x01",
                  !strcmp(lua_tostring(L, -2), "mouse") && !strcmp(lua_tostring(L, -1), "~mouse") &&
                      strncmp(s_frames, "aa133000006d6f75736500", 22) == 0 &&
                      strstr(s_frames, " aa133000017e6d6f75736500") &&
                      strlen(s_frames) == 2 * (2 * (3 + 22 + 1) + 1)); // two frames: header, 22-byte block, CRC
            lua_settop(L, obj - 1);
        }
        {
            int obj = new_obj();
            check("SMART_PANEL execute on another class / channel -> -1",
                  m->drv->io_execute(m, L, obj, 5, 0, 0, obj + 1, 0) == -1 &&
                      m->drv->io_execute(m, L, obj, 30, 99, 0, obj + 1, 0) == -1);
            lua_settop(L, obj - 1);
        }
        frames_reset();
        lua_set(m, 30, 0, 1, 7); // invalid Mode -> monostable
        check_frames("SMART_PANEL invalid Mode -> class 0x17 [01 00 00]", "aa1317010000af ");

        // sensor config on set(): class 0x16 [sensor, Sensitivity / 100 ms, Threshold x 10 LE16]
        // (real CLU, light: 0.3 -> 03 00, 30 -> 2c 01, 30000 ms -> ff); MinValue sends nothing
        frames_reset();
        lua_set(m, 21, 0, 1, 0.3);
        lua_set(m, 21, 0, 1, 30);
        lua_set(m, 21, 0, 2, 30000);
        lua_set(m, 21, 0, 3, 10);
        lua_set(m, 20, 0, 2, 1234);
        {
            char got_sensor_config[128];
            frames_tokens(got_sensor_config, sizeof got_sensor_config);
            check("SMART_PANEL sensor Threshold / Sensitivity -> class 0x16",
                  strcmp(got_sensor_config, "16:01050300 16:01052c01 16:01ff2c01 16:000c0100 ") == 0);
        }

        // sensors: threshold / range from features, signed temperature, short records ignored
        lua_set(m, 20, 0, 1, 0.5);
        lua_set(m, 20, 0, 3, 10);
        lua_set(m, 20, 0, 4, 30);
        lua_set(m, 21, 0, 1, 2);
        posts_reset();
        status(m, "01 02 02 00 c4 09");             // 25.00
        status(m, "01 02 02 00 e2 09");             // 25.30: below the 0.5 threshold
        status(m, "01 02 02 00 1c 0c");             // 31.00: rise + out of range (max 30)
        status(m, "01 02 02 00 9c ff");             // -1.00: lower, still out of range
        status(m, "02 06 01 01 00 07 02 10 64 00"); // short record skipped; light 1.00
        status(m, "00 00 00 00 e6 00 25 00 00 00 00 ad 01"); // sensor frame (real panel): 23.0 C, light 3.7 %
        check_posts("SMART_PANEL sensors: threshold, range, signed temperature, light, sensor frame",
                    "TMP[0]=25 TMP[0]=25.3 TMP[0]=31 TMP!0 TMP!1 TMP!3 TMP[0]=-1 TMP!0 TMP!2 LGT[0]=1 "
                    "TMP[0]=23 TMP!0 TMP!1 LGT[0]=3.7 LGT!0 LGT!1 ");
    }

    // ---------------- ROLLER_SH_DIN_3: remaining commands and features
    {
        tfbus_module_t *m = module(&tfbus_drv_roller_sh_din3, 6);
        for (int c = 0; c < 3; c++) {
            char n[16];
            sprintf(n, "Q%d", c);
            m->drv->io_new(m, 24, c, n);
        }
        m->drv->init(m);
        frames_reset();
        lua_set(m, 24, 0, 14, 20000); // UpMax
        lua_set(m, 24, 0, 15, 21000); // DownMax
        lua_set(m, 24, 0, 16, 500);   // Offset
        lua_set(m, 24, 0, 17, 1);     // other feature: stored generically only
        lua_set(m, 7, 0, 14, 1);      // other class
        lua_set(m, 24, 5, 14, 1);     // no such channel
        check("roller UpMax/DownMax/Offset after init -> 3 channel reconfigurations",
              strncmp(s_frames, "aa06f0", 6) == 0 && count_frames(s_frames, "aa06f00c020b") == 3);

        frames_reset();
        lua_exec(m, 24, 0, 2, 0, 0); // Start: reverse of the default last direction (down) -> up
        check_frames("roller Start -> up", "aa06f006010801010152 ");
        frames_reset();
        lua_exec(m, 24, 0, 4, 0, 0); // Hold: direction change -> down
        lua_exec(m, 24, 0, 5, 0, 0); // HoldUp
        lua_exec(m, 24, 0, 8, 1, 0); // Calibration(0): down
        check("roller Hold (reverse) / HoldUp / Calibration(down)",
              strncmp(s_frames, "aa06f0060108010102", 18) == 0 && strstr(s_frames, " aa06f006010801010152 aa06f0060108010102"));
        frames_reset();
        lua_exec(m, 24, 0, 99, 0, 0);
        {
            int obj = new_obj();
            check("roller unknown method: nothing sent; other class / channel -> -1",
                  !s_frames[0] && m->drv->io_execute(m, L, obj, 7, 0, 0, obj + 1, 0) == -1 &&
                      m->drv->io_execute(m, L, obj, 24, 3, 0, obj + 1, 0) == -1);
            lua_settop(L, obj - 1);
        }

        lua_exec(m, 24, 1, 13, 1, 1); // block ch2
        posts_reset();
        status(m, "02 01 01 02 00 16 03 00 07 32 00"); // position of an unknown channel
        check("roller status: blocked channel keeps its state, unknown channel ignored",
              !strstr(s_posts, "Q1[") && !strstr(s_posts, "[7]"));
        reset_module(m);
    }

    // ---------------- ROLLER_SH_DIN (old firmware): no timing configuration on the wire
    {
        tfbus_module_t *m = module(&tfbus_drv_roller_sh_din, 2);
        m->drv->io_new(m, 24, 0, "RS");
        m->drv->init(m);
        frames_reset();
        lua_set(m, 24, 0, 1, 20000); // MaxTime
        lua_set(m, 24, 0, 14, 20000);
        check_frames("ROLLER_SH_DIN MaxTime / UpMax after init: nothing sent", "");
    }

    // ---------------- esp_timer exhausted: drivers keep working without their timers
    {
        int nt = s_ntimers;
        s_ntimers = 32;
        tfbus_module_t *r = module(&tfbus_drv_roller_sh_din3, 8);
        r->drv->io_new(r, 24, 0, "RT");
        tfbus_module_t *d = module(&tfbus_drv_io_module_din8, 10);
        d->drv->io_new(d, 4, 0, "DT");
        r->drv->init(r);
        frames_reset();
        lua_exec(r, 24, 0, 0, 1, 1000); // timed MoveUp without a stop timer
        lua_exec(d, 4, 0, 1, 0, 0);
        check_frames("no esp_timer left: roller MoveUp / DOUT SwitchOn still sent",
                     "aa08f00601080101015c aa0af00601080101015e ");
        s_ntimers = nt;
    }

    // ---------------- IO_MODULE_DIN_8 / TOUCH_PANEL_FM_4: remaining features
    {
        tfbus_module_t *m = module(&tfbus_drv_io_module_din8, 11);
        m->drv->io_new(m, 3, 0, "DI");
        m->drv->io_new(m, 4, 0, "DO");
        lua_set(m, 3, 0, 3, 200); // HoldInterval
        int obj = new_obj();
        check("DIN_8: unknown DOUT method -> -1", m->drv->io_execute(m, L, obj, 4, 0, 9, obj + 1, 0) == -1);
        lua_settop(L, obj - 1);

        tfbus_module_t *t = module(&tfbus_drv_touch_panel_fm4, 0x10);
        t->drv->io_new(t, 7, 0, "TB");
        t->drv->io_new(t, 21, 0, "TL");
        lua_set(t, 21, 0, 1, 5);
        lua_set(t, 21, 0, 3, 1);
        lua_set(t, 21, 0, 4, 50);
        frames_reset();
        lua_exec(t, 7, 0, 9, 0, 0);
        check_frames("touch panel unknown button method: nothing sent", "");
        posts_reset();
        status(t, "01 07 02 10 64 00");
        status(t, "01 07 02 10 a0 0f"); // 40.00: +39 >= threshold 5
        status(t, "01 07 02 10 70 17"); // 60.00: out of range (max 50)
        check_posts("touch panel light: first value, threshold, range",
                    "TL[0]=1 TL[0]=40 TL!0 TL!1 TL[0]=60 TL!0 TL!1 TL!3 ");
    }

    // ---------------- DIMMER_MOSFET_DIN (expected frames: real CLU_2 -> DIM1186, addr 1)
    {
#define D_R0    "aa01f00a01060500000000000053 "
#define D_R500  "aa01f00a0106050000f4010000a6 "
#define D_R1000 "aa01f00a0106050000e8030000b8 "
#define D_R2000 "aa01f00a0106050000d007000084 "
#define D_R3000 "aa01f00a0106050000b80b0000e0 "
#define D_L(hex) "aa01f008010c030000" hex " "
        tfbus_module_t *m = module(&tfbus_drv_dimmer_mosfet_din, 1);
        m->sn = 0x1314874b;
        m->drv->io_new(m, 5, 0, "DIM");
        frames_reset();
        m->drv->init(m);
        check_frames("dimmer init: nothing sent before Lua sets a value (as the real CLU)", "");
        posts_reset();
        status(m, "02 01 02 10 2c 01 00 01 01 00");
        check_posts("dimmer first status: module level taken silently", "DIM[0]=0.3 ");
        status(m, "02 01 02 10 00 00 00 01 01 00"); // the real module's level
        posts_reset();

        frames_reset();
        lua_set(m, 5, 0, 3, 0.32); // MaxValue (OM.LUA OnInit)
        check_frames("dimmer SetMaxValue: nothing sent", "");
        lua_set(m, 5, 0, 0, 0.1);
        lua_set(m, 5, 0, 0, 0);
        check_frames("dimmer SetValue(0.1), SetValue(0): RampTime 500 + level",
                     D_R500 D_L("640039") D_R500 D_L("00005d"));
        check_posts("dimmer 0 -> 0.1 -> 0: events", "DIM!0 DIM!3 DIM!1 DIM!0 DIM!4 DIM!2 ");

        frames_reset();
        lua_execn(m, 5, 0, 2, 1, (lua_Number[]){0});       // SwitchOn(0)
        lua_execn(m, 5, 0, 3, 1, (lua_Number[]){0});       // SwitchOff(0)
        lua_execn(m, 5, 0, 2, 2, (lua_Number[]){0, 2000}); // SwitchOn(0, 2000)
        lua_execn(m, 5, 0, 3, 2, (lua_Number[]){0, 0});    // SwitchOff(0, 0): explicit 0 sent as is
        check_frames("dimmer SwitchOn / SwitchOff: MaxValue / 0, Ramp absent = RampTime, given = as is",
                     D_R500 D_L("40011c") D_R500 D_L("00005d") D_R2000 D_L("40011c") D_R0 D_L("00005d"));

        frames_reset();
        posts_reset();
        lua_execn(m, 5, 0, 1, 1, (lua_Number[]){1500}); // Switch(1500): on for 1.5 s
        timers_advance(1499000);
        check_frames("dimmer Switch(1500): on", D_R500 D_L("40011c"));
        frames_reset();
        timers_advance(1000);
        check_frames("dimmer timed: back to 0 at expiry, level only (no SET_RAMP_TIME)", D_L("00005d"));
        check_posts("dimmer timed: on events, Value posted + off events at expiry",
                    "DIM!0 DIM!3 DIM!1 DIM[0]=0 DIM!0 DIM!4 DIM!2 ");

        // light timer expiry dropped by a full defer queue: the overdue scan runs it by deadline
        lua_execn(m, 5, 0, 1, 1, (lua_Number[]){1500});
        s_defer_full = true;
        frames_reset();
        timers_advance(1500000);
        s_defer_full = false;
        check_frames("dimmer timed: expiry dropped with a full defer queue", "");
        m->drv->overdue(m);
        check_frames("dimmer overdue: dropped expiry runs by deadline", D_L("00005d"));
        frames_reset();
        m->drv->overdue(m);
        check_frames("dimmer overdue: runs once", "");
        posts_reset();

        // HoldValue(3000): 33/1000 per call, ramp 3000; a pause starts a new hold the other way
        s_now_us += 2000000;
        frames_reset();
        for (int i = 0; i < 5; i++) {
            lua_execn(m, 5, 0, 0, 1, (lua_Number[]){3000});
            s_now_us += 230000;
        }
        s_now_us += 1300000;
        for (int i = 0; i < 3; i++) {
            lua_execn(m, 5, 0, 0, 1, (lua_Number[]){3000});
            s_now_us += 230000;
        }
        check_frames("dimmer HoldValue(3000) x5, pause, x3 == capture",
                     D_R3000 D_L("21007c") D_R3000 D_L("42001f") D_R3000 D_L("63003e") D_R3000 D_L("8400d9")
                     D_R3000 D_L("a500f8") D_R3000 D_L("8400d9") D_R3000 D_L("63003e") D_R3000 D_L("42001f"));
        lua_set(m, 5, 0, 0, 0);
        s_now_us += 2000000;
        frames_reset();
        lua_execn(m, 5, 0, 0, 0, NULL); // Ramp absent: RampTime 500 -> 0.2 per call
        s_now_us += 150000;
        lua_execn(m, 5, 0, 0, 0, NULL);
        check_frames("dimmer HoldValue() = RampTime: 0.2 per call, clamped to MaxValue",
                     D_R500 D_L("c80095") D_R500 D_L("40011c"));
        s_now_us += 1500000;
        frames_reset();
        for (int i = 0; i < 5; i++) {
            lua_execn(m, 5, 0, 0, 1, (lua_Number[]){1000});
            s_now_us += 180000;
        }
        check_frames("dimmer HoldValue(1000) from MaxValue: down, stays at 0 == capture",
                     D_R1000 D_L("dc0081") D_R1000 D_L("780025") D_R1000 D_L("140049") D_R1000 D_L("00005d")
                     D_R1000 D_L("00005d"));

        // StartLevel / RampTime go to the module at once
        frames_reset();
        lua_set(m, 5, 0, 6, 0.2);
        lua_set(m, 5, 0, 0, 0.05);
        lua_set(m, 5, 0, 6, 0);
        lua_set(m, 5, 0, 1, 1000);
        lua_set(m, 5, 0, 0, 0.1);
        lua_set(m, 5, 0, 1, 500);
        check_frames("dimmer SetStartLevel / SetRampTime sent at once == capture",
                     "aa01f008010e030000c80097 " D_R500 D_L("32006f") "aa01f008010e03000000005f "
                     D_R1000 D_R1000 D_L("640039") D_R500);

        // LastValue mode, clamping
        frames_reset();
        posts_reset();
        lua_set(m, 5, 0, 0, 0.15);
        lua_execn(m, 5, 0, 3, 1, (lua_Number[]){0});
        lua_execn(m, 5, 0, 2, 3, (lua_Number[]){0, 0, 1}); // SwitchOn LastValue, Ramp 0
        lua_execn(m, 5, 0, 1, 3, (lua_Number[]){0, 0, 1}); // Switch LastValue -> off
        lua_set(m, 5, 0, 0, 0.5);                      // above MaxValue 0.32
        lua_set(m, 5, 0, 0, -1);
        check_frames("dimmer LastValue / clamping == capture",
                     D_R500 D_L("9600cb") D_R500 D_L("00005d") D_R0 D_L("9600cb") D_R0 D_L("00005d")
                     D_R500 D_L("40011c") D_R500 D_L("00005d"));
        check_posts("dimmer out of range -> OnOutOfRange",
                    "DIM!0 DIM!3 DIM!0 DIM!4 DIM!2 DIM!0 DIM!3 DIM!1 DIM!0 DIM!4 DIM!2 "
                    "DIM!5 DIM!0 DIM!3 DIM!1 DIM!5 DIM!0 DIM!4 DIM!2 ");

        // Status: a level other than the target (after the hold-off) is taken over
        lua_set(m, 5, 0, 0, 0.01);
        s_now_us += 2000000;
        posts_reset();
        status(m, "02 01 02 10 0a 00 00 01 01 00");
        check_posts("dimmer status == target: nothing", "");
        status(m, "02 01 02 10 00 00 00 01 01 00");
        check_posts("dimmer status level dropped (module power cycle): Value + events",
                    "DIM[0]=0 DIM!0 DIM!4 DIM!2 ");
        lua_set(m, 5, 0, 0, 0.2);
        posts_reset();
        status(m, "02 01 02 10 00 00 00 01 01 00");
        check_posts("dimmer stale status right after a command ignored", "");
        lua_set(m, 5, 0, 6, 0.2);
        frames_reset();
        m->drv->init(m);
        check_frames("dimmer init after re-addressing re-applies StartLevel and the level",
                     "aa01f008010e030000c80097 " D_R0 D_L("c80095"));
        lua_set(m, 5, 0, 6, 0);
        check("dimmer: other class / unknown method -> -1",
              lua_execn(m, 5, 0, 9, 0, NULL) == -1 && lua_execn(m, 4, 0, 1, 0, NULL) == -1);

        // fw 3.0.2: last value in non-volatile memory, debounced
        nvs_reset();
        lua_set(m, 5, 0, 0, 0.25);
        timers_advance(4999000);
        check("dimmer last value: not written before 5 s", nvs_commits == 0);
        lua_set(m, 5, 0, 0, 0.27);
        timers_advance(4999000);
        check("dimmer last value: restarted by a newer change", nvs_commits == 0);
        timers_advance(1000);
        const nvs_entry_t *e = nvs_peek("clu_light", "d1314874b");
        uint32_t lvl = 0;
        if (e) {
            memcpy(&lvl, e->val, sizeof lvl);
        }
        check("dimmer last value: written 5 s after the last change (NVS clu_light/d1314874b = 270)",
              nvs_commits == 1 && lvl == 270);
        lua_set(m, 5, 0, 0, 0);
        timers_advance(5000000);
        check("dimmer last value: switching off does not overwrite it", nvs_commits == 1);
        reset_module(m);
        m->drv->io_new(m, 5, 0, "DIM"); // CLU restart: state rebuilt, last value from NVS
        frames_reset();
        lua_execn(m, 5, 0, 2, 3, (lua_Number[]){0, 0, 1}); // SwitchOn LastValue
        check_frames("dimmer last value survives a restart (SwitchOn LastValue -> 0.27)", D_R0 D_L("0e0152"));
        lua_set(m, 5, 0, 0, 0.5);
        reset_module(m);
        check("dimmer deinit flushes a pending last-value save", nvs_commits == 2);
#undef D_L
    }

    // ---------------- LED_RGBW_DIN (expected frames: real CLU_2 -> LED3942, addr 5)
    {
#define R_RAMP(t) "aa05f0120206050003" t "0000060500" "02" t "00004e aa05f0120206050001" t "0000060500" "00" t "00004e "
#define R_0    R_RAMP("0000")
#define R_V(r, g, b, w, x) "aa05f01604050210" "00" r "05021001" g "05021002" b "05021003" w x " "
        tfbus_module_t *m = module(&tfbus_drv_led_rgbw_din, 5);
        m->drv->io_new(m, 9, 0, "LED");
        m->drv->io_new(m, 12, 0, "POW");
        frames_reset();
        m->drv->init(m);
        check_frames("RGBW init: nothing sent before Lua sets a colour", "");

        // OM.LUA OnInit / earlier state: #520000 (V 0.32)
        lua_exec_str(m, 6, "#520000", -1);
        frames_reset();
        posts_reset();
        lua_execn(m, 9, 0, 0, 1, (lua_Number[]){0.5f});   // SetValue(0.5)
        lua_execn(m, 9, 0, 1, 1, (lua_Number[]){120});    // SetHue(120)
        lua_execn(m, 9, 0, 2, 1, (lua_Number[]){0.5f});   // SetSaturation(0.5)
        check_frames("RGBW SetValue / SetHue / SetSaturation == capture (per-channel ramp, truncated values)",
                     R_0 R_V("7f", "00", "00", "00", "32") R_0 R_V("00", "7f", "00", "00", "32")
                     R_0 R_V("3f", "7f", "3f", "00", "32"));
        check_posts("RGBW changes: change + rise, then change only", "LED!0 LED!3 LED!0 LED!0 ");
        frames_reset();
        lua_execn(m, 9, 0, 3, 1, (lua_Number[]){255});   // SetRedValue
        check("RGBW SetRedValue(255): H 19 S 0.75 V 1 (truncated)",
              s_feat[1] == 19 && s_feat[2] == (float)0.75 && s_feat[0] == 1);
        lua_execn(m, 9, 0, 4, 1, (lua_Number[]){10});    // SetGreenValue
        lua_execn(m, 9, 0, 5, 1, (lua_Number[]){20});    // SetBlueValue
        check("RGBW SetBlueValue(20): H 357 S 0.96", s_feat[1] == 357 && s_feat[2] == (float)0.96);
        lua_execn(m, 9, 0, 12, 1, (lua_Number[]){100});  // SetWhiteValue
        lua_exec_str(m, 6, "#102030", -1);
        check("RGBW SetRGBvalue(#102030): H 210 S 0.66 V 0.18",
              s_feat[1] == 210 && s_feat[2] == (float)0.66 && s_feat[0] == (float)0.18);
        lua_exec_str(m, 6, "#ff0000", 1000);
        lua_execn(m, 9, 0, 0, 2, (lua_Number[]){0.3f, 0}); // SetValue(0.3, 0)
        check_frames("RGBW SetRed/Green/Blue/White, SetRGBvalue (ramp 1000 -> 100 x 10 ms) == capture",
                     R_0 R_V("ff", "7f", "3f", "00", "f2") R_0 R_V("ff", "0a", "3f", "00", "87")
                     R_0 R_V("ff", "0a", "14", "00", "ac") R_0 R_V("ff", "0a", "14", "64", "c8")
                     R_0 R_V("10", "20", "30", "64", "29") R_RAMP("6400") R_V("ff", "00", "00", "64", "d6")
                     R_0 R_V("4c", "00", "00", "64", "65"));
        check("RGBW SetRGBvalue malformed -> Lua error", !lua_exec_str(m, 6, "#12345", -1));

        frames_reset();
        posts_reset();
        lua_execn(m, 9, 0, 10, 1, (lua_Number[]){0}); // SwitchOff: W too
        lua_execn(m, 9, 0, 9, 1, (lua_Number[]){0});  // SwitchOn: MaxValue, W stays 0
        check_frames("RGBW SwitchOff / SwitchOn == capture",
                     R_0 R_V("00", "00", "00", "00", "4d") R_0 R_V("ff", "00", "00", "00", "b2"));
        check_posts("RGBW off / on events", "LED!0 LED!4 LED!2 LED!0 LED!3 LED!1 ");
        frames_reset();
        posts_reset();
        lua_execn(m, 9, 0, 11, 1, (lua_Number[]){1500}); // Switch(1500): off for 1.5 s
        timers_advance(1500000);
        check_frames("RGBW Switch(1500): off, restored at expiry without ramp frames",
                     R_0 R_V("00", "00", "00", "00", "4d") R_V("ff", "00", "00", "00", "b2"));
        check_posts("RGBW timed: restored, features + RGB string posted",
                    "LED!0 LED!4 LED!2 LED[0]=1 LED[1]=0 LED[2]=1 LED[3]=255 LED[4]=0 LED[5]=0 "
                    "LED[15]=0 LED[6]=#FF0000 LED!0 LED!3 LED!1 ");

        // Hold*: one direction shared by all Hold* methods
        s_now_us += 2000000;
        frames_reset();
        for (int i = 0; i < 3; i++) {
            lua_execn(m, 9, 0, 7, 1, (lua_Number[]){3000}); // HoldValue: at MaxValue -> down 0.03
            s_now_us += 180000;
        }
        s_now_us += 1500000;
        for (int i = 0; i < 3; i++) {
            lua_execn(m, 9, 0, 8, 1, (lua_Number[]){3000}); // HoldHue: new hold -> up 12, ramp 0
            s_now_us += 180000;
        }
        s_now_us += 1500000;
        for (int i = 0; i < 2; i++) {
            lua_execn(m, 9, 0, 13, 1, (lua_Number[]){1000}); // HoldRedValue: new hold -> down 26
            s_now_us += 180000;
        }
        s_now_us += 1500000;
        for (int i = 0; i < 2; i++) {
            lua_execn(m, 9, 0, 16, 1, (lua_Number[]){1000}); // HoldWhiteValue: new hold -> up 26
            s_now_us += 180000;
        }
        check_frames("RGBW HoldValue / HoldHue / HoldRed / HoldWhite == capture",
                     R_RAMP("2c01") R_V("f7", "00", "00", "00", "ba") R_RAMP("2c01") R_V("ef", "00", "00", "00", "a2")
                     R_RAMP("2c01") R_V("e8", "00", "00", "00", "a5")
                     R_0 R_V("e8", "2e", "00", "00", "8b") R_0 R_V("e8", "5c", "00", "00", "f9")
                     R_0 R_V("e8", "8b", "00", "00", "2e")
                     R_RAMP("6400") R_V("ce", "8b", "00", "00", "08") R_RAMP("6400") R_V("b4", "8b", "00", "00", "72")
                     R_RAMP("6400") R_V("b4", "8b", "00", "1a", "68") R_RAMP("6400") R_V("b4", "8b", "00", "34", "46"));

        // HoldHue wraps 0 <-> 359 (captured from #730000, after an upward hold)
        lua_execn(m, 9, 0, 12, 1, (lua_Number[]){0});
        lua_execn(m, 9, 0, 3, 2, (lua_Number[]){115, 420});
        lua_execn(m, 9, 0, 4, 1, (lua_Number[]){0});
        frames_reset();
        s_now_us += 1500000;
        lua_execn(m, 9, 0, 8, 1, (lua_Number[]){3000}); // new hold: down
        s_now_us += 180000;
        lua_execn(m, 9, 0, 8, 1, (lua_Number[]){3000});
        s_now_us += 1500000;
        lua_execn(m, 9, 0, 8, 1, (lua_Number[]){3000}); // new hold: up
        s_now_us += 180000;
        lua_execn(m, 9, 0, 8, 1, (lua_Number[]){3000});
        check_frames("RGBW HoldHue 0 -> 359 -> 347, then 359 -> 0 == capture",
                     R_0 R_V("72", "00", "01", "00", "3e") R_0 R_V("72", "00", "18", "00", "27")
                     R_0 R_V("72", "00", "01", "00", "3e") R_0 R_V("72", "00", "00", "00", "3f"));

        // Corrections, RampTime, Min/MaxValue
        frames_reset();
        lua_set(m, 9, 0, 10, 50);
        lua_set(m, 9, 0, 11, 80);
        lua_set(m, 9, 0, 12, 90);
        lua_set(m, 9, 0, 7, 500);
        lua_set(m, 9, 0, 8, 0.5);
        lua_set(m, 9, 0, 9, 0);
        check_frames("RGBW corrections / RampTime sent at once, Min/MaxValue not == capture",
                     "aa05f0080107031000320070 aa05f0080107031001500013 aa05f00801070310025a001a " R_RAMP("3200"));
        frames_reset();
        posts_reset();
        lua_execn(m, 9, 0, 0, 1, (lua_Number[]){1});
        check_frames("RGBW SetValue(1) above MaxValue 0.5: clamped, RampTime, values not corrected",
                     R_RAMP("3200") R_V("7f", "00", "00", "00", "32"));
        check_posts("RGBW out of range -> OnOutOfRange", "LED!5 LED!0 LED!3 ");
        frames_reset();
        m->drv->init(m);
        check_frames("RGBW init after re-addressing re-applies corrections and the colour",
                     "aa05f0080107031000320070 aa05f0080107031001500013 aa05f00801070310025a001a "
                     R_0 R_V("7f", "00", "00", "00", "32"));

        // black: saturation 0, SwitchOn then gives white
        lua_set(m, 9, 0, 8, 1);
        lua_set(m, 9, 0, 7, 0);
        lua_exec_str(m, 6, "#000000", -1);
        check("RGBW black: S 0, V 0", s_feat[2] == 0 && s_feat[0] == 0);
        frames_reset();
        lua_execn(m, 9, 0, 9, 1, (lua_Number[]){0});
        check_frames("RGBW SwitchOn after black: white == capture", R_0 R_V("ff", "ff", "ff", "00", "b2"));

        // PowerSupplyVoltage from status (0.01 V); channel echo records ignored
        posts_reset();
        status(m, "04 04 02 08 00 7f 04 02 08 01 00 04 02 08 02 00 04 02 08 03 00");
        status(m, "01 02 02 10 72 09"); // 24.18 (CLU_2): above default MaxValue 24 -> OnOutOfRange
        status(m, "01 02 02 10 5e 09"); // 23.98: back in range; < 0.5 V, no change event
        status(m, "01 02 02 10 34 08"); // 21.00: still in range, change -2.98
        status(m, "01 02 02 10 d0 07"); // 20.00 out of range
        status(m, "01 02 02 10 60 09"); // 24.00 back
        check_posts("PowerSupplyVoltage: first value, range, sensitivity",
                    "POW[0]=24.18 POW[1]=100.75 POW!3 POW[0]=23.98 POW[1]=99.9167 POW!6 "
                    "POW[0]=21 POW[1]=87.5 POW!0 POW!1 "
                    "POW[0]=20 POW[1]=83.3333 POW!0 POW!1 POW!3 POW[0]=24 POW[1]=100 POW!0 POW!2 POW!6 ");
        check("LED: other class / unknown method -> -1",
              lua_execn(m, 9, 0, 99, 0, NULL) == -1 && lua_execn(m, 12, 0, 0, 0, NULL) == -1);

        // ---- LED_CHANNEL 1 (class 49, ch 0), OM.LUA-style init
#define C_OUT(t, v, x) "aa05f00f0206050000" t "0000050210" "00" v x " "
        m->drv->io_new(m, 49, 0, "LCH");
        frames_reset();
        posts_reset();
        lua_set(m, 49, 0, 1, 0);
        lua_set(m, 49, 0, 2, 255);
        lua_set(m, 49, 0, 3, 0);
        lua_set(m, 49, 0, 4, 0);
        lua_set(m, 49, 0, 5, 0);
        lua_set(m, 49, 0, 6, 0);
        check_frames("LED_CHANNEL init sets: only DistributedLogicGroup sent == capture", "aa05f009010f0400000100005d ");
        frames_reset();
        lua_execn(m, 49, 0, 0, 1, (lua_Number[]){100});
        lua_execn(m, 49, 0, 0, 1, (lua_Number[]){300});
        lua_execn(m, 49, 0, 0, 2, (lua_Number[]){101, 500});
        lua_execn(m, 49, 0, 2, 1, (lua_Number[]){0});
        lua_execn(m, 49, 0, 1, 1, (lua_Number[]){0});
        lua_execn(m, 49, 0, 0, 1, (lua_Number[]){50});
        lua_execn(m, 49, 0, 2, 1, (lua_Number[]){0});
        lua_execn(m, 49, 0, 1, 3, (lua_Number[]){0, 0, 1}); // SwitchOn LastValue
        lua_execn(m, 49, 0, 3, 1, (lua_Number[]){0});       // Switch -> off
        check_frames("LED_CHANNEL SetValue / SwitchOff / SwitchOn (LastValue) / Switch == capture",
                     C_OUT("0000", "64", "22") C_OUT("0000", "ff", "b9") C_OUT("6400", "65", "47")
                     C_OUT("0000", "00", "46") C_OUT("0000", "ff", "b9") C_OUT("0000", "32", "74")
                     C_OUT("0000", "00", "46") C_OUT("0000", "32", "74") C_OUT("0000", "00", "46"));
        check_posts("LED_CHANNEL: SetValue(300) -> OnOutOfRange; Value only from the module", "LCH!5 ");
        frames_reset();
        lua_execn(m, 49, 0, 3, 1, (lua_Number[]){1500}); // Switch(1500): on, back after 1.5 s
        timers_advance(1500000);
        check_frames("LED_CHANNEL Switch(1500) == capture", C_OUT("0000", "ff", "b9") C_OUT("0000", "00", "46"));
        frames_reset();
        const lua_Number rr[][2] = {{100, 1}, {10, 200}, {100, 999}, {10, 1001}, {100, 1500}, {10, 3500}, {100, 15000}};
        for (int i = 0; i < 7; i++) {
            lua_execn(m, 49, 0, 0, 2, rr[i]);
        }
        check_frames("LED_CHANNEL ramp in whole seconds == capture",
                     C_OUT("0000", "64", "22") C_OUT("0000", "0a", "4c") C_OUT("6400", "64", "46")
                     C_OUT("6400", "0a", "28") C_OUT("c800", "64", "ea") C_OUT("9001", "0a", "dd")
                     C_OUT("dc05", "64", "fb"));
        lua_execn(m, 49, 0, 0, 1, (lua_Number[]){0});
        status(m, "01 04 02 08 00 00");
        // Hold: runs on the module; start once, stop ~0.5 s after the last call
        s_now_us += 2000000;
        frames_reset();
        for (int i = 0; i < 3; i++) {
            lua_execn(m, 49, 0, 4, 1, (lua_Number[]){3000});
            timers_advance(210000);
        }
        timers_advance(1000000);
        for (int i = 0; i < 2; i++) {
            lua_execn(m, 49, 0, 5, 1, (lua_Number[]){1000});
            timers_advance(210000);
        }
        timers_advance(1000000);
        for (int i = 0; i < 2; i++) {
            lua_execn(m, 49, 0, 6, 1, (lua_Number[]){1000});
            timers_advance(210000);
        }
        timers_advance(1000000);
        check_frames("LED_CHANNEL HoldValue / HoldValueUp / HoldValueDown == capture",
                     "aa05f01002060500002c0100001303000001ff8d aa05f0080113030000000046 "
                     "aa05f0100206050000640000001303000001ffc4 aa05f0080113030000000046 "
                     "aa05f01002060500006400000013030000020038 aa05f0080113030000000046 ");
        posts_reset();
        status(m, "01 04 02 08 00 54");
        status(m, "01 04 02 08 00 46");
        check_posts("LED_CHANNEL Value + events from the module's report",
                    "LCH[0]=84 LCH!0 LCH!1 LCH!3 LCH[0]=70 LCH!0 LCH!4 ");
        posts_reset();
        status(m, "01 04 02 08 00 00");
        check_posts("LED_CHANNEL module reports 0 -> OnSwitchOff", "LCH[0]=0 LCH!0 LCH!2 LCH!4 ");
        status(m, "01 04 02 08 00 46"); // back to 70 for the tests below
        frames_reset();
        lua_set(m, 49, 0, 1, 1000);
        lua_set(m, 49, 0, 2, 200);
        lua_execn(m, 49, 0, 0, 1, (lua_Number[]){250});
        lua_set(m, 49, 0, 3, 10);
        lua_execn(m, 49, 0, 0, 1, (lua_Number[]){0});
        check_frames("LED_CHANNEL RampTime / Min / MaxValue: not sent, used == capture",
                     C_OUT("6400", "c8", "ea") C_OUT("6400", "0a", "28"));
        m->drv->io_new(m, 49, 1, "LCH2");
        frames_reset();
        lua_set(m, 49, 1, 4, 5);
        check_frames("LED_CHANNEL 2 DistributedLogicGroup 5 == capture", "aa05f009010f04000101050059 ");
#undef C_OUT

        // ---- LED_CCT 2 (class 72, ch 1: warm channel 2, cold channel 3)
#define T_OUT(ch, t, v, x) "aa05f00f02060500" ch t "0000050210" ch v x " "
        m->drv->io_new(m, 72, 1, "CCT");
        lua_set(m, 72, 1, 5, 0);
        lua_set(m, 72, 1, 6, 255);
        lua_set(m, 72, 1, 7, 0);
        frames_reset();
        posts_reset();
        lua_execn(m, 72, 1, 1, 1, (lua_Number[]){50});
        lua_execn(m, 72, 1, 2, 1, (lua_Number[]){200});
        status(m, "02 04 02 08 02 64 04 02 08 03 64");
        lua_execn(m, 72, 1, 2, 2, (lua_Number[]){100, 1000});
        status(m, "02 04 02 08 02 32 04 02 08 03 32");
        lua_execn(m, 72, 1, 1, 2, (lua_Number[]){80, 1000});
        status(m, "02 04 02 08 02 50 04 02 08 03 14");
        lua_execn(m, 72, 1, 0, 2, (lua_Number[]){6500, 2000}); // no report follows (as captured)
        lua_set(m, 72, 1, 5, 1000);
        lua_execn(m, 72, 1, 2, 1, (lua_Number[]){50});
        status(m, "01 04 02 08 02 00");
        status(m, "01 04 02 08 03 32");
        lua_execn(m, 72, 1, 0, 1, (lua_Number[]){2700});
        status(m, "02 04 02 08 02 32 04 02 08 03 00");
        lua_execn(m, 72, 1, 5, 1, (lua_Number[]){0}); // SwitchOff
        check_frames("LED_CCT SetColorTemp* / SetValue / SwitchOff, per-channel ramps == capture",
                     T_OUT("02", "0000", "00", "46") T_OUT("03", "0000", "00", "46")
                     T_OUT("02", "0000", "64", "22") T_OUT("03", "0000", "64", "22")
                     T_OUT("02", "c700", "32", "b3") T_OUT("03", "c700", "32", "b3")
                     T_OUT("02", "ff00", "50", "e9") T_OUT("03", "ff00", "14", "ad")
                     T_OUT("02", "fe01", "00", "b9") T_OUT("03", "fe01", "64", "dd")
                     T_OUT("02", "3e00", "00", "78") T_OUT("03", "a600", "32", "d2")
                     T_OUT("02", "fe01", "32", "8b") T_OUT("03", "fe01", "00", "b9")
                     T_OUT("02", "6300", "00", "25") T_OUT("03", "1300", "00", "55"));
        lua_execn(m, 72, 1, 2, 1, (lua_Number[]){200});
        lua_execn(m, 72, 1, 0, 1, (lua_Number[]){3000});
        check("LED_CCT SetColorTemp(3000): ColorTemp 3000, 92 %, Value 200",
              s_feat[0] == 3000 && s_feat[1] == 92 && s_feat[2] == 200);
        lua_execn(m, 72, 1, 1, 1, (lua_Number[]){33});
        check("LED_CCT SetColorTempPercent(33): 5246 K", s_feat[0] == 5246 && s_feat[1] == 33);
        posts_reset();
        lua_execn(m, 72, 1, 2, 1, (lua_Number[]){300}); // above MaxValue 255
        check("LED_CCT SetValue(300) -> OnOutOfRange first", strncmp(s_posts, "CCT!4 ", 6) == 0);

        // Hold*: on the module, towards targets from MaxValue / Value and the warm share
        lua_set(m, 72, 1, 5, 0);
        lua_execn(m, 72, 1, 0, 1, (lua_Number[]){4000});
        lua_execn(m, 72, 1, 2, 1, (lua_Number[]){0});
        status(m, "02 04 02 08 02 00 04 02 08 03 00");
        s_now_us += 2000000;
        frames_reset();
        lua_execn(m, 72, 1, 6, 1, (lua_Number[]){3000});
        timers_advance(210000);
        lua_execn(m, 72, 1, 6, 1, (lua_Number[]){3000});
        timers_advance(1500000);
        lua_execn(m, 72, 1, 7, 1, (lua_Number[]){3000});
        timers_advance(1500000);
        lua_execn(m, 72, 1, 8, 1, (lua_Number[]){3000});
        timers_advance(1500000);
        check_frames("LED_CCT HoldValue / Up / Down (4000 K: 168 + 87) == capture",
                     "aa05f01002060500022c0100001303000201a8da aa05f01002060500032c01000013030003015725 "
                     "aa05f00e0213030002000013030003000052 "
                     "aa05f01002060500022c0100001303000201a8da aa05f01002060500032c01000013030003015725 "
                     "aa05f00e0213030002000013030003000052 "
                     "aa05f01002060500022c01000013030002020071 aa05f01002060500032c01000013030003020071 "
                     "aa05f00e0213030002000013030003000052 ");
        posts_reset();
        status(m, "02 04 02 08 02 1a 04 02 08 03 9c"); // after a hold: Value / colour from the module
        check_posts("LED_CCT report after a hold: Warm/Cold, ColorTemp/%/Value, events",
                    "CCT[3]=26 CCT[4]=156 CCT[0]=5957 CCT[1]=14 CCT[2]=182 CCT!1 CCT!0 CCT!2 ");
        frames_reset();
        s_now_us += 2000000;
        lua_execn(m, 72, 1, 9, 1, (lua_Number[]){3000}); // HoldColorTemp: first = warmer
        timers_advance(1500000);
        status(m, "02 04 02 08 02 45 04 02 08 03 72");
        lua_execn(m, 72, 1, 10, 1, (lua_Number[]){3000}); // HoldColorTempWarm
        timers_advance(1500000);
        status(m, "02 04 02 08 02 6d 04 02 08 03 4a");
        lua_execn(m, 72, 1, 11, 1, (lua_Number[]){3000}); // HoldColorTempCool
        timers_advance(1500000);
        check_frames("LED_CCT HoldColorTemp / Warm / Cool (towards Value) == capture",
                     "aa05f01002060500022c0100001303000201b6c4 aa05f01002060500032c01000013030003020071 "
                     "aa05f00e0213030002000013030003000052 "
                     "aa05f01002060500022c0100001303000201b7c5 aa05f01002060500032c01000013030003020071 "
                     "aa05f00e0213030002000013030003000052 "
                     "aa05f01002060500022c01000013030002020071 aa05f01002060500032c0100001303000301b7c5 "
                     "aa05f00e0213030002000013030003000052 ");
        status(m, "02 04 02 08 02 47 04 02 08 03 6f");
        lua_set(m, 72, 1, 5, 1000);
        frames_reset();
        lua_execn(m, 72, 1, 2, 1, (lua_Number[]){0});
        check_frames("LED_CCT SetValue(0) from the module's 71 + 111, RampTime 1000 == capture",
                     T_OUT("02", "0001", "00", "47") T_OUT("03", "a300", "00", "e5"));
#undef T_OUT

        // timed SwitchOn: back to the previous Value at expiry (timer context: posted, not stored)
        lua_execn(m, 72, 1, 4, 1, (lua_Number[]){2000}); // SwitchOn(2000)
        check("LED_CCT SwitchOn(2000): Value = MaxValue", s_feat[2] == 255);
        frames_reset();
        posts_reset();
        timers_advance(1999000);
        check_frames("LED_CCT timed SwitchOn: nothing sent before expiry", "");
        timers_advance(1000);
        check("LED_CCT timed SwitchOn: both channels off at expiry", count_frames(s_frames, "aa05f00f") == 2);
        check("LED_CCT timed SwitchOn: Value 0, Change + Off posted at expiry",
              strstr(s_posts, "CCT[2]=0 CCT!0 CCT!3 ") != NULL);

        // revert dropped by a full defer queue: LED_RGBW's overdue scan reaches the CCT timer
        lua_execn(m, 72, 1, 4, 1, (lua_Number[]){2000});
        s_defer_full = true;
        frames_reset();
        timers_advance(2000000);
        s_defer_full = false;
        check_frames("LED_CCT timed SwitchOn: revert dropped with a full defer queue", "");
        m->drv->overdue(m);
        check("LED_CCT overdue: dropped revert runs by deadline", count_frames(s_frames, "aa05f00f") == 2);
        frames_reset();
        m->drv->overdue(m);
        check_frames("LED_CCT overdue: runs once", "");
        reset_module(m);
#undef R_RAMP
#undef R_0
#undef R_V
    }

    // ---------------- ANALOG_DIN (emulated on-board analog inputs + 1-Wire hub, tfbus_vmod.h format)
    {
        tfbus_module_t *m = module(&tfbus_drv_analog_din, 0x14);
        m->sn = 0x19000001;
        m->drv->io_new(m, 12, 0, "AIN1");
        m->drv->io_new(m, 12, 1, "AIN2");
        m->drv->io_new(m, 73, 0, "HUB");
        lua_set(m, 12, 0, 2, 2);  // Scale 2
        lua_set(m, 12, 0, 6, 10); // MaxValue 10 (Sensitivity default 0.01 V)
        posts_reset();
        status(m, "02 20 0e 00 dc05 0000 0000 0000 0000 0000 0000 21 02 00 01 01");
        check_posts("ANALOG_DIN first status: Value = Raw x Scale, Value%, RawValue; no events",
                    "AIN1[0]=3 AIN1[1]=30 AIN1[4]=1.5 AIN2[0]=0 AIN2[1]=0 AIN2[4]=0 ");
        posts_reset();
        status(m, "02 20 0e 00 e105 0000 0000 0000 0000 0000 0000 21 02 00 01 01");
        check_posts("change below Sensitivity: values only", "AIN1[0]=3.01 AIN1[1]=30.1 AIN1[4]=1.505 ");
        posts_reset();
        status(m, "02 20 0e 00 ec13 0000 0000 0000 0000 0000 0000 21 02 00 01 01");
        check_posts("above MaxValue: OnValueChange + OnValueRise, OnOutOfRange, OnSwitchOn",
                    "AIN1[0]=10.2 AIN1[1]=102 AIN1[4]=5.1 AIN1!0 AIN1!2 AIN1!3 AIN1!4 ");
        posts_reset();
        status(m, "02 20 0e 00 0000 0000 0000 0000 0000 0000 0000 21 02 00 01 01");
        check_posts("down to 0: OnValueChange + OnValueLower, OnInRange, OnSwitchOff",
                    "AIN1[0]=0 AIN1[1]=0 AIN1[4]=0 AIN1!0 AIN1!1 AIN1!6 AIN1!5 ");
        posts_reset();
        status(m, "02 20 0e 00 0000 0000 0000 0000 0000 0000 0000 21 02 00 02 02");
        check_posts("hub: a finished search fires OnRefreshCompleted", "HUB!0 ");
        frames_reset();
        lua_exec(m, 73, 0, 0, 0, 0);
        check("hub RefreshSensors -> MODULE_CMD record 22", count_frames(s_frames, "aa14f0050122") == 1);
        check("AnalogOUT methods: no hardware, not implemented", lua_execn(m, 13, 0, 8, 0, NULL) == -1);

        // ---------------- ONE_WIRE sensor on that hub
        tfbus_module_t *t = module(&tfbus_drv_one_wire, 0x15);
        tfbus_module_t *undeclared = module(&tfbus_drv_one_wire, 0x16);
        undeclared->name[0] = 0; // found on the bus, not in OM.LUA
        t->drv->io_new(t, 23, 0, "T1");
        lua_set(t, 23, 0, 1, 0.5); // Threshold
        lua_set(t, 23, 0, 2, -55);
        lua_set(t, 23, 0, 3, 30);  // MaxValue
#define SENSOR(state, temp) "01 23 0f 00 " state " " temp " 01000019 289078563412005a"
        posts_reset();
        status(t, SENSOR("02", "0000"));
        check_posts("ONE_WIRE found, not read yet: Status 2, no value", "T1[4]=2 ");
        posts_reset();
        status(t, SENSOR("01", "6608"));
        check_posts("first reading: Status 1 + Value, no OnConnect", "T1[4]=1 T1[0]=21.5 ");
        posts_reset();
        status(t, SENSOR("01", "8408"));
        check_posts("change below Threshold: value only", "T1[0]=21.8 ");
        posts_reset();
        status(t, SENSOR("01", "1c0c"));
        check_posts("above MaxValue: OnValueChange + OnValueRise + OnOutOfRange", "T1[0]=31 T1!0 T1!1 T1!3 ");
        posts_reset();
        status(t, SENSOR("00", "1c0c"));
        check_posts("sensor not answering: Status 0 + OnDisconnect", "T1[4]=0 T1!5 ");
        posts_reset();
        status(t, SENSOR("01", "1c0c"));
        check_posts("back: Status 1 + OnConnect", "T1[4]=1 T1!4 ");
        // 32-bit Lua (CLU_LUA_32BITS) keeps only the low 32 bits of the 48-bit serial, like the driver's cast.
        check("HubSerialNumber / SensorSerialNumber (48-bit ROM serial) exact",
              lua_get_int(t, 23, 0, 5) == 0x19000001 &&
                  lua_get_int(t, 23, 0, 6) == (lua_Integer)0x001234567890LL);
        check("other features: stored value", lua_get_int(t, 23, 0, 0) == -1);

        // hub counts: declared sensors whose status names this hub
        status(undeclared, SENSOR("01", "1c0c"));
        t->online = undeclared->online = true;
        s_registry[0] = m;
        s_registry[1] = t;
        s_registry[2] = undeclared;
        s_registry_count = 3;
        check("hub: ConfiguredSensors 1, ActiveSensors 1, InactiveSensors 0, ReportedSensors 2",
              lua_get_int(m, 73, 0, 0) == 1 && lua_get_int(m, 73, 0, 1) == 1 && lua_get_int(m, 73, 0, 2) == 0 &&
                  lua_get_int(m, 73, 0, 3) == 2);
        posts_reset();
        t->drv->on_online(t, false);
        t->online = false;
        check_posts("module unreachable: Status 3 + OnDisconnect", "T1[4]=3 T1!5 ");
        check("hub: unreachable sensor counts as inactive",
              lua_get_int(m, 73, 0, 1) == 0 && lua_get_int(m, 73, 0, 2) == 1);
        s_registry_count = 0;
#undef SENSOR
    }

    release_modules();
    lua_close(L);

    printf("\n%s (%d failures)\n", failures ? "FAILED" : "PASSED", failures);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}

/** @brief Free every module module() created, as a registry reset would: driver deinit, then its state. */
static void release_modules(void)
{
    for (int i = 0; i < s_created_module_count; i++) {
        reset_module(s_created_modules[i]);
        free(s_created_modules[i]);
    }
    s_created_module_count = 0;
}

/** @brief What the master does on a registry reset (Lua reload): driver deinit, then its state freed. */
static void reset_module(tfbus_module_t *reset_target)
{
    if (reset_target->drv_ctx && reset_target->drv->deinit) {
        reset_target->drv->deinit(reset_target);
    }
    free(reset_target->drv_ctx);
    reset_target->drv_ctx = NULL;
}
