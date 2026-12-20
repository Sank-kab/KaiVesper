// SPDX-License-Identifier: GPL-2.0-only
// (nx2 fork) The stand-in module: a fallback for services the console
// refuses a game. A game started over another title's description (its
// main.npdm, as tools that run a game from SD card files do) may only open
// that title's services. When it asks SM for one it may not open, SM answers
// "not allowed" (0x1015) and the game's SDK ends the game. With this module,
// only then, the game is given a session of the module's own, which answers
// every request with "done, nothing" (or what such a service says when it
// has nothing). What the game does with that service doesn't work; the game
// goes on. Every other request goes to the kernel as before.
//
// The game's kernel capabilities give it no system call to make sessions or
// events of its own, so the module's sessions are handles the kernel never
// sees: rtld runs the module's initializer before the game's main, and it
// patches the system calls in the game's SDK that take a handle (send a
// request, close, wait, clear, reset) to branch to the module first. Each
// patched call goes through a trampoline in this module (hooks.s) and
// standinSvc below. Handles that aren't the module's go to the kernel.
//
// The patches are written through RO (kaihenWriteCode), on an ldr:ro session
// attached to the game (kaihenAttachProcess), and checked: a call is
// patched only where its instruction is the one expected. When anything is
// missing (no SDK SM client, no RO session, too many calls to patch), the
// module does nothing and the game runs as it would without it.
//
// Not stood in for: services without which nothing works (graphics, input,
// file system, applets, audio and other core ones). Their refusal stays as
// SM gives it.
#include <switch.h>
#include <kaihen.h>
#include "../standin_abi.h"

/// rtld keeps its record of this module here; MOD0 points at it.
__attribute__((visibility("hidden"), aligned(16))) u8 kaihenModuleObject[0x400];

// The game SDK's SM client, as in the attach module.
extern Result nnSmInitialize(void) __asm__("_ZN2nn2sm10InitializeEv")
    __attribute__((weak));
extern void nnSmFinalize(void) __asm__("_ZN2nn2sm8FinalizeEv")
    __attribute__((weak));
extern Result nnSmGetServiceHandle(Handle* out, const char* name, size_t length)
    __asm__("_ZN2nn2sm16GetServiceHandleEPNS_3svc6HandleEPKcm") __attribute__((weak));
extern void nnOsSetUserExceptionHandler(void (*handler)(void*), void* stack, size_t stack_size, void* exc_info)
    __asm__("_ZN2nn2os23SetUserExceptionHandlerEPFvPNS0_17UserExceptionInfoEEPvmS2_") __attribute__((weak));
extern void nnOsSetSdkUserExceptionHandler(int (*handler)(void*), void* stack, size_t stack_size, void* exc_info)
    __asm__("_ZN2nn2os26SetSdkUserExceptionHandlerEPFbPNS0_17UserExceptionInfoEEPvmS2_") __attribute__((weak));
extern void nnOsEnableUserExceptionHandlerOnDebugging(int enable)
    __asm__("_ZN2nn2os37EnableUserExceptionHandlerOnDebuggingEb") __attribute__((weak));
extern void nnDiagInitAbortObserverHolder(void* holder, void (*obs)(const void*))
    __asm__("_ZN2nn4diag29InitializeAbortObserverHolderEPNS0_19AbortObserverHolderEPFvRKNS0_9AbortInfoEE") __attribute__((weak));
extern void nnDiagRegisterAbortObserver(void* holder)
    __asm__("_ZN2nn4diag21RegisterAbortObserverEPNS0_19AbortObserverHolderE") __attribute__((weak));
extern void nnDiagInitSdkAbortObserverHolder(void* holder, void (*obs)(const void*))
    __asm__("_ZN2nn4diag32InitializeSdkAbortObserverHolderEPNS0_22SdkAbortObserverHolderEPFvRKNS0_12SdkAbortInfoEE") __attribute__((weak));
extern void nnDiagRegisterSdkAbortObserver(void* holder)
    __asm__("_ZN2nn4diag24RegisterSdkAbortObserverEPNS0_22SdkAbortObserverHolderE") __attribute__((weak));
extern void nnOeFinishStartupLogo(void)
    __asm__("_ZN2nn2oe17FinishStartupLogoEv") __attribute__((weak));

// hooks.s
extern void standinEntry16(void);
extern void standinEntry12(void);
extern void standinEntry17(void);
extern void standinEntry18(void);
extern void standinEntry21(void);
extern void standinEntry22(void);
extern void standinEntry08(void);
extern void standinEntry0D(void);
extern void standinEntry0F(void);
extern void standinEntry26(void);
extern void standinEntry07(void);
extern void standinEntry01(void);
extern void standinEntry1F(void);
extern void standinEntry2C(void);
extern void standinEntryBrk(void);
extern u32 standinTrampolines[];
#define MAX_SITES 256
#define STANDIN_HOOK_FRAME_SIZE 0xc0u  /* Must match sub/add sp in hooks.s */

/// Optional runtime diagnostics configuration, patched in the uncompressed
/// data segment by KaiVesper when "Stand-in Debug Log" is enabled.
__attribute__((used, visibility("hidden"))) volatile StandinDebugBlob standinDebug = {
    STANDIN_DEBUG_MAGIC, 0, 0, "/vesper/standin.log"
};

#define HST_FLAG_HAS_UID     STANDIN_HST_FLAG_HAS_UID
#define HST_FLAG_AUTO_LOGO   STANDIN_HST_FLAG_AUTO_LOGO
#define HST_FLAG_SPOOF_LANG  STANDIN_HST_FLAG_SPOOF_LANG
#define HST_FLAG_NO_VIDCAP   STANDIN_HST_FLAG_NO_VIDCAP
#define HST_FLAG_VIRT_NACP   STANDIN_HST_FLAG_VIRT_NACP
#define HST_FLAG_HEN_SM      STANDIN_HST_FLAG_HEN_SM

/// Runtime Host/Target profile patched by KaiVesper so weak/mismatched Hosts
/// (0 MB saves, StartupUserAccount=0, JP-only, manual logo, VideoCapture=0)
/// can boot target games cleanly.
__attribute__((used, visibility("hidden"))) volatile StandinHostBlob standinHost = {
    STANDIN_HOST_MAGIC, 0, STANDIN_HST_FLAG_HEN_SM, 0, 0, 0, 0, 0, 64, 64
};

static Handle hen_sm_handle = INVALID_HANDLE;
static u64 allowed_cpu_mask;
static u64 allowed_prio_mask;
static int standin_no_ro;
static void dbgLogSm(const char* tag, const char* name, const char* extra);
static void saveAnswerPlain(u8* m, u32 result, u32 session);
static void saveAnswerDomain(u8* m, u32 result, const u8* raw, u32 raw_size, u32 object);

/* --- Zero-ldr:ro ELF64 SDK symbol lookup & safe rtld interposition --- */
typedef struct { s64 d_tag; u64 d_val; } Elf64DynLocal;
typedef struct {
    u32 st_name;
    u8  st_info;
    u8  st_other;
    u16 st_shndx;
    u64 st_value;
    u64 st_size;
} Elf64SymLocal;

static u64 sdk_mod_base;
static const Elf64SymLocal* sdk_symtab;
static const char* sdk_strtab;
static const u32* sdk_hashtab;
static u32 sdk_sym_count;
static int sdk_lookup_inited;

static int strEqFull(const char* a, const char* b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

static u32 elfSysvHash(const char* name) {
    u32 h = 0;
    for (const u8* p = (const u8*)name; *p; p++) {
        h = (h << 4) + *p;
        const u32 g = h & 0xF0000000u;
        if (g) h ^= g >> 24;
        h &= ~g;
    }
    return h;
}

static void sdkInitLookupOnce(void) {
    if (__atomic_exchange_n(&sdk_lookup_inited, 1, __ATOMIC_ACQ_REL)) return;
    if (!nnSmGetServiceHandle) return;
    MemoryInfo mi = {0};
    u32 pg = 0;
    if (R_FAILED(svcQueryMemory(&mi, &pg, (u64)(uintptr_t)nnSmGetServiceHandle)) ||
        !(mi.perm & Perm_X) || !mi.size)
        return;
    const u64 base = mi.addr;
    u64 mod0 = 0;
    if (mi.perm & Perm_R) {
        const u32 off = *(const u32*)(uintptr_t)(base + 4);
        if (off >= 8 && off < 0x20000000u) mod0 = base + off;
    } else {
        /* XOM .text: MOD0 sits at the start of .rodata (Perm_R immediately following .text) */
        MemoryInfo rmi = {0};
        if (R_SUCCEEDED(svcQueryMemory(&rmi, &pg, base + mi.size)) && (rmi.perm & Perm_R) && rmi.size >= 0x20) {
            for (u64 k = 0; k + 0x1C <= rmi.size && k < 0x1000; k += 4) {
                if (*(const u32*)(uintptr_t)(rmi.addr + k) == 0x30444F4Du) {
                    mod0 = rmi.addr + k;
                    break;
                }
            }
        }
    }
    if (!mod0) return;
    MemoryInfo mmi = {0};
    if (R_FAILED(svcQueryMemory(&mmi, &pg, mod0)) || !(mmi.perm & Perm_R)) return;
    if (*(const u32*)(uintptr_t)mod0 != 0x30444F4Du) return;  // "MOD0"
    const s32 dyn_rel = *(const s32*)(uintptr_t)(mod0 + 4);
    const u64 dyn_addr = (u64)((s64)mod0 + (s64)dyn_rel);
    MemoryInfo dmi = {0};
    if (R_FAILED(svcQueryMemory(&dmi, &pg, dyn_addr)) || !(dmi.perm & Perm_R)) return;
    const Elf64DynLocal* dyn = (const Elf64DynLocal*)(uintptr_t)dyn_addr;
    u64 sym_off = 0, str_off = 0, hash_off = 0;
    for (u32 k = 0; k < 128 && dyn[k].d_tag != 0; k++) {
        if (dyn[k].d_tag == 4) hash_off = dyn[k].d_val;
        else if (dyn[k].d_tag == 5) str_off = dyn[k].d_val;
        else if (dyn[k].d_tag == 6) sym_off = dyn[k].d_val;
    }
    if (!sym_off || !str_off) return;
    u32 nsyms = 0;
    const u32* valid_htab = 0;
    if (hash_off) {
        const u64 hash_addr = base + hash_off;
        MemoryInfo hmi = {0};
        if (R_SUCCEEDED(svcQueryMemory(&hmi, &pg, hash_addr)) && (hmi.perm & Perm_R) &&
            hash_addr + 8 <= hmi.addr + hmi.size) {
            const u32* htab = (const u32*)(uintptr_t)hash_addr;
            const u32 nbucket = htab[0];
            const u32 nchain = htab[1];
            nsyms = nchain;
            if (nbucket > 0 && nbucket <= 0x100000u && nchain > 0 && nchain <= 0x100000u &&
                hash_addr + (2ull + (u64)nbucket + (u64)nchain) * 4ull <= hmi.addr + hmi.size) {
                valid_htab = htab;
            }
        }
    } else if (str_off > sym_off) {
        nsyms = (u32)((str_off - sym_off) / sizeof(Elf64SymLocal));
    }
    if (!nsyms || nsyms > 0x100000u) return;
    sdk_mod_base = base;
    sdk_strtab = (const char*)(uintptr_t)(base + str_off);
    sdk_hashtab = valid_htab;
    sdk_sym_count = nsyms;
    __atomic_store_n(&sdk_symtab, (const Elf64SymLocal*)(uintptr_t)(base + sym_off), __ATOMIC_RELEASE);
}

static void* sdkFindSym(const char* want) {
    if (!__atomic_load_n(&sdk_symtab, __ATOMIC_ACQUIRE)) sdkInitLookupOnce();
    const Elf64SymLocal* syms = __atomic_load_n(&sdk_symtab, __ATOMIC_ACQUIRE);
    if (!syms || !sdk_strtab || !sdk_sym_count) return 0;
    const u32* htab = sdk_hashtab;
    if (htab) {
        const u32 nbucket = htab[0];
        const u32 nchain = htab[1];
        const u32* buckets = htab + 2;
        const u32* chains = buckets + nbucket;
        u32 idx = buckets[elfSysvHash(want) % nbucket];
        for (u32 steps = 0; idx != 0 && idx < nchain && idx < sdk_sym_count && steps < nchain; steps++) {
            if (syms[idx].st_shndx != 0 && syms[idx].st_value &&
                strEqFull(sdk_strtab + syms[idx].st_name, want)) {
                return (void*)(uintptr_t)(sdk_mod_base + syms[idx].st_value);
            }
            idx = chains[idx];
        }
        return 0;
    }
    for (u32 i = 1; i < sdk_sym_count; i++) {
        if (syms[i].st_shndx == 0 || !syms[i].st_value) continue;
        if (strEqFull(sdk_strtab + syms[i].st_name, want)) {
            return (void*)(uintptr_t)(sdk_mod_base + syms[i].st_value);
        }
    }
    return 0;
}

typedef u32 (*OpenUserFn)(void*, const u64*);
static OpenUserFn getOpenUserFn(void) {
    static OpenUserFn fn_cache;
    static u8 resolved;
    OpenUserFn fn = __atomic_load_n(&fn_cache, __ATOMIC_ACQUIRE);
    if (!fn && !__atomic_load_n(&resolved, __ATOMIC_ACQUIRE)) {
        fn = (OpenUserFn)sdkFindSym("_ZN2nn7account8OpenUserEPNS0_10UserHandleERKNS0_3UidE");
        __atomic_store_n(&fn_cache, fn, __ATOMIC_RELEASE);
        __atomic_store_n(&resolved, 1, __ATOMIC_RELEASE);
    }
    return fn;
}

/* Safe rtld interposition wrappers:
 * - On normal Hosts (ldr:ro present): transparent passthrough to exefs/sdk.
 * - On zero-ldr:ro Hosts (!patched): graceful weak-Host fallback without SVC hooks. */
__attribute__((visibility("default"), used, section(".text.rtld_wrap")))
u32 _ZN2nn2fs14EnsureSaveDataERKNS_7account3UidE(const void* uid) {
    typedef u32 (*Fn)(const void*);
    static Fn real_fn;
    static u8 resolved;
    Fn fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn && !__atomic_load_n(&resolved, __ATOMIC_ACQUIRE)) {
        fn = (Fn)sdkFindSym("_ZN2nn2fs14EnsureSaveDataERKNS_7account3UidE");
        __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
        __atomic_store_n(&resolved, 1, __ATOMIC_RELEASE);
    }
    const u32 rc = fn ? fn(uid) : 0u;
    if (rc && standin_no_ro && (standinHost.flags & HST_FLAG_VIRT_NACP)) return 0u;
    return rc;
}

__attribute__((visibility("default"), used, section(".text.rtld_wrap")))
u32 _ZN2nn3ngc15ProfanityFilter10InitializeEPvm(void* self, void* work, u64 sz) {
    typedef u32 (*Fn)(void*, void*, u64);
    static Fn real_fn;
    static u8 resolved;
    Fn fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn && !__atomic_load_n(&resolved, __ATOMIC_ACQUIRE)) {
        fn = (Fn)sdkFindSym("_ZN2nn3ngc15ProfanityFilter10InitializeEPvm");
        __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
        __atomic_store_n(&resolved, 1, __ATOMIC_RELEASE);
    }
    const u32 rc = fn ? fn(self, work, sz) : 0u;
    if (rc && standin_no_ro) return 0u;
    return rc;
}

__attribute__((visibility("default"), used, section(".text.rtld_wrap")))
u32 _ZN2nn3ngc15ProfanityFilter10InitializeEPvmb(void* self, void* work, u64 sz, u8 flag) {
    typedef u32 (*Fn)(void*, void*, u64, u8);
    static Fn real_fn;
    static u8 resolved;
    Fn fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn && !__atomic_load_n(&resolved, __ATOMIC_ACQUIRE)) {
        fn = (Fn)sdkFindSym("_ZN2nn3ngc15ProfanityFilter10InitializeEPvmb");
        __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
        __atomic_store_n(&resolved, 1, __ATOMIC_RELEASE);
    }
    const u32 rc = fn ? fn(self, work, sz, flag) : 0u;
    if (rc && standin_no_ro) return 0u;
    return rc;
}

__attribute__((visibility("default"), used, section(".text.rtld_wrap")))
u64 _ZN2nn2oe18GetDesiredLanguageEv(void) {
    typedef u64 (*Fn)(void);
    static Fn real_fn;
    static u8 resolved;
    if (standin_no_ro && (standinHost.flags & HST_FLAG_SPOOF_LANG) && standinHost.desired_lang_code) {
        return standinHost.desired_lang_code;
    }
    Fn fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn && !__atomic_load_n(&resolved, __ATOMIC_ACQUIRE)) {
        fn = (Fn)sdkFindSym("_ZN2nn2oe18GetDesiredLanguageEv");
        __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
        __atomic_store_n(&resolved, 1, __ATOMIC_RELEASE);
    }
    return fn ? fn() : standinHost.desired_lang_code;
}

__attribute__((visibility("default"), used, section(".text.rtld_wrap")))
u32 _ZN2nn7account18GetPreselectedUserEPNS0_3UidE(void* out_uid) {
    typedef u32 (*Fn)(void*);
    static Fn real_fn;
    static u8 resolved;
    Fn fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn && !__atomic_load_n(&resolved, __ATOMIC_ACQUIRE)) {
        fn = (Fn)sdkFindSym("_ZN2nn7account18GetPreselectedUserEPNS0_3UidE");
        __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
        __atomic_store_n(&resolved, 1, __ATOMIC_RELEASE);
    }
    const u32 rc = fn ? fn(out_uid) : 0x1e018196u;
    if (rc && out_uid && standinHost.active && (standinHost.flags & HST_FLAG_HAS_UID)) {
        u64* dst = (u64*)out_uid;
        dst[0] = standinHost.uid_lo;
        dst[1] = standinHost.uid_hi;
        if (standinDebug.debug_log) dbgLogSm("SYNTH_UID", "rtld", "GetPreselectedUser");
        return 0u;
    }
    return rc;
}

__attribute__((visibility("default"), used, section(".text.rtld_wrap")))
u32 _ZN2nn7account19OpenPreselectedUserEPNS0_10UserHandleE(void* out_handle) {
    typedef u32 (*Fn)(void*);
    static Fn real_fn;
    static u8 resolved;
    Fn fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn && !__atomic_load_n(&resolved, __ATOMIC_ACQUIRE)) {
        fn = (Fn)sdkFindSym("_ZN2nn7account19OpenPreselectedUserEPNS0_10UserHandleE");
        __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
        __atomic_store_n(&resolved, 1, __ATOMIC_RELEASE);
    }
    const u32 rc = fn ? fn(out_handle) : 0x1e018196u;
    if (rc && out_handle && standinHost.active && (standinHost.flags & HST_FLAG_HAS_UID)) {
        OpenUserFn open_user_fn = getOpenUserFn();
        if (open_user_fn) {
            const u64 uid[2] = { standinHost.uid_lo, standinHost.uid_hi };
            const u32 orc = open_user_fn(out_handle, uid);
            if (!orc) {
                if (standinDebug.debug_log) dbgLogSm("SYNTH_UID", "rtld", "OpenPreselectedUser");
                return 0u;
            }
        }
    }
    return rc;
}

__attribute__((visibility("default"), used, section(".text.rtld_wrap")))
u8 _ZN2nn7account22TryOpenPreselectedUserEPNS0_10UserHandleE(void* out_handle) {
    typedef u8 (*Fn)(void*);
    static Fn real_fn;
    static u8 resolved;
    Fn fn = __atomic_load_n(&real_fn, __ATOMIC_ACQUIRE);
    if (!fn && !__atomic_load_n(&resolved, __ATOMIC_ACQUIRE)) {
        fn = (Fn)sdkFindSym("_ZN2nn7account22TryOpenPreselectedUserEPNS0_10UserHandleE");
        __atomic_store_n(&real_fn, fn, __ATOMIC_RELEASE);
        __atomic_store_n(&resolved, 1, __ATOMIC_RELEASE);
    }
    const u8 ok = fn ? fn(out_handle) : 0u;
    if (!ok && out_handle && standinHost.active && (standinHost.flags & HST_FLAG_HAS_UID)) {
        OpenUserFn open_user_fn = getOpenUserFn();
        if (open_user_fn) {
            const u64 uid[2] = { standinHost.uid_lo, standinHost.uid_hi };
            if (open_user_fn(out_handle, uid) == 0u) {
                if (standinDebug.debug_log) dbgLogSm("SYNTH_UID", "rtld", "TryOpenPreselectedUser");
                return 1u;
            }
        }
    }
    return ok;
}

static u32 dbgPutHex(char* dst, u32 pos, u32 cap, u32 v);
static void dbgLogSm(const char* tag, const char* name, const char* extra);
static void dbgLogIpc(const char* svc, u32 cmd, int domain, int first, u32 result);
static void dbgTrackHandle(u32 h, const char* name);
static void dbgLogHostErr(u32 h, u32 cmd, u32 rc);
static void dbgLogSvcErr(const char* tag, u32 h, u32 cmd, u32 rc);
static void dbgLogBreak(const u64* r);
static void dbgLogAbortBrk(const u64* r);
static void dbgLogExit(const u64* r);
static void dbgLogPort(const char* name, u32 rc);
static void dbgInstallHandlersOnce(void);

static u32 rd32(const volatile u8* p) {
    return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24;
}
static void put32(u8* p, u32 v) {
    p[0] = (u8)v, p[1] = (u8)(v >> 8), p[2] = (u8)(v >> 16), p[3] = (u8)(v >> 24);
}
static void zero(u8* p, u32 n) {
    for (u32 k = 0; k < n; k++) p[k] = 0;
}
static int starts(const char* n, const char* with) {
    for (; *with; n++, with++)
        if (*n != *with) return 0;
    return 1;
}
static int same8(const char* a, const volatile char* b) {
    for (u32 k = 0; k < 8; k++) {
        if (a[k] != b[k]) return 0;
        if (!a[k]) return 1;
    }
    return 1;
}

// ---- the module's sessions ------------------------------------------------

/// A handle of the module's: a bit set that no kernel handle has.
#define STOOD_HANDLE(h) (((u32)(h) & 0xF0000000u) == 0x40000000u)
#define STOOD 64
static struct {
    char name[9];
    u8 calls[256];  // answers to each command (its low byte), see standinAnswer
} stood[STOOD];
static u32 stood_count, stood_objects, stood_handles;
/// What each handle is: the service (low byte = index) and the session's kind
/// (high byte: 'n' session SM gave, 'd' domain, 's' sub-session). Packed into
/// a u16 and accessed atomically so (kind, index) never tears across threads.
static u16 stood_of[1024];

static u32 stoodHandle(void) {
    return 0x40000000u | (1 + (__atomic_fetch_add(&stood_handles, 1, __ATOMIC_RELAXED) & 0x0FFFFFFFu));
}
static void stoodSet(u32 h, char kind, u32 index) {
    const u16 packed = (u16)(((u16)(u8)kind << 8) | (u16)(index & 0xFFu));
    __atomic_store_n(&stood_of[h & 1023], packed, __ATOMIC_RELEASE);
}

static u8* tls(void) {
    u8* p;
    __asm__("mrs %0, tpidrro_el0" : "=r"(p));
    return p;
}

/// The data of a message: after "SFCI" (a request) or "SFCO" (an answer).
static const u8* payload(const u8* m, const char* magic) {
    for (u32 o = 8; o < 0xF0; o += 4)
        if (m[o] == magic[0] && m[o + 1] == magic[1] && m[o + 2] == magic[2] && m[o + 3] == magic[3]) return m + o;
    return 0;
}
/// The result of an answer in the shorter (TIPC) form: the first word after
/// the header and its handles.
static u32 shortResult(const u8* m) {
    u32 at = 8;
    if (rd32(m + 4) >> 31) {
        const u32 d = rd32(m + 8);
        at = 12 + ((d & 1) ? 8 : 0) + 4 * ((d >> 1 & 15) + (d >> 5 & 15));
    }
    return at + 4 <= 0x100 ? rd32(m + at) : 0;
}

/// The services no stand-in is of use for: with nothing behind them there is
/// no picture, no pad, no file. Non-core Switch 2 audio services (auddmg:u,
/// audsmx:u) are intentionally NOT excluded so they can be stood in for.
static int neverStood(const char* n) {
    static const char* const core[] = {"nv", "vi:", "dispdrv", "gsv", "hid", "fsp", "applet",
                                       "audout", "audren", "audin", "aud:u", "audctl",
                                       "ldr", "sm:", "lm", "apm", "set", "time", "pl:", "ro:", "pm:"};
    for (u32 k = 0; k < sizeof core / sizeof *core; k++)
        if (starts(n, core[k])) return 1;
    return 0;
}

/// Whether the SDK may still be given the service in another form, so that
/// the refusal is left as SM gave it.
static int otherFormLikely(const char* name) {
    if (starts(name, "bcat") || starts(name, "ldn")) return 0;
    u32 stem = 0;
    while (stem < 8 && name[stem] && name[stem] != ':') stem++;
    const char* suffix = name + stem;
    return strEqFull(suffix, ":a") || strEqFull(suffix, ":s") ||
           strEqFull(suffix, ":sys") || strEqFull(suffix, ":m") ||
           strEqFull(suffix, ":r") || strEqFull(suffix, ":e") ||
           strEqFull(suffix, ":su") || strEqFull(suffix, ":sc") ||
           strEqFull(suffix, ":aa") || strEqFull(suffix, ":u1");
}

/// Strictly offline / local hardware services allowed for Tier 2 real escalation
/// via kaiHEN's henGetServiceManager(). Network & telemetry services (bsd:u, ssl,
/// nifm:u, nsd:u, sfdnsres, prepo:u, erpt:c, friend:u, olsc:u, bcat:u, ldn:u)
/// are intentionally EXCLUDED so a game never leaks online under a Host Title ID.
static int henSmAllowed(const char* n) {
    static const char* const safe[] = {
        "hwopus", "mm:u", "pl:u", "pl:s", "mii:u", "mii:e", "ngc:u",
        "nfp:user", "nfc:user", "nfc:mf:u",
        "aud:u", "auddmg:u", "audsmx:u", "audren:u", "audout:u", "audin:u", "audctl",
        "set", "set:sys", "set:cal", "time:u", "time:a",
        "apm", "irs", "pcm", "grc:c", "caps:su", "caps:u",
        "nvdrv", "nvdrv:a", "nvdrv:s", "vi:u", "vi:m", "vi:s", "gsv1", "hid"
    };
    for (u32 k = 0; k < sizeof safe / sizeof *safe; k++)
        if (same8(n, safe[k])) return 1;
    return 0;
}

/// Opens a real kernel session through HEN's borrowed SM proxy (preserving TLS).
__attribute__((noinline)) static int henSmOpen(const char* name, u32* out_h) {
    *out_h = 0;
    if (hen_sm_handle == INVALID_HANDLE) return 0;
    u8* t = tls();
    u8 saved_tls[0x100];
    for (u32 k = 0; k < 0x100; k++) saved_tls[k] = t[k];
    zero(t, 0x100);
    put32(t, 4);
    put32(t + 4, 10);
    put32(t + 16, 0x49434653u);
    put32(t + 24, 1);  // sm::GetServiceHandle
    for (u32 k = 0; k < 8; k++) t[32 + k] = (u8)name[k];
    int ok = 0;
    if (svcSendSyncRequest(hen_sm_handle) == 0) {
        const u8* ans = payload(t, "SFCO");
        const u32 said = ans ? rd32(ans + 8) : 1u;
        if (!said && (rd32(t + 4) >> 31)) {
            const u32 d = rd32(t + 8);
            const u32 off = 12 + ((d & 1) ? 8 : 0) + 4 * ((d >> 1) & 15);
            if (((d >> 5) & 15) >= 1 && off + 4 <= 0x100) {
                *out_h = rd32(t + off);
                ok = (*out_h != 0);
            }
        }
    }
    for (u32 k = 0; k < 0x100; k++) t[k] = saved_tls[k];
    return ok;
}

/// On Switch 2 Hosts that expose aud:u instead of legacy audin:u/audout:u/audren:u,
/// bridge directly via Host aud:u cmd 0/1/2 (identical kernel objects, zero escalation).
__attribute__((noinline)) static int audBridgeOpen(u32 host_sm, int is_tipc, const char* name, u32* out_h) {
    *out_h = 0;
    u32 bridge_cmd = ~0u;
    if (same8(name, "audin:u")) bridge_cmd = 0;
    else if (same8(name, "audout:u")) bridge_cmd = 1;
    else if (same8(name, "audren:u")) bridge_cmd = 2;
    else return 0;

    u8* t = tls();
    u8 saved_tls[0x100];
    for (u32 k = 0; k < 0x100; k++) saved_tls[k] = t[k];
    int ok = 0;
    u32 audu_h = 0;
    zero(t, 0x100);
    if (is_tipc) {
        put32(t, 17);
        put32(t + 4, 2);
        const char an[8] = {'a','u','d',':','u',0,0,0};
        for (u32 k = 0; k < 8; k++) t[8 + k] = (u8)an[k];
    } else {
        put32(t, 4);
        put32(t + 4, 10);
        put32(t + 16, 0x49434653u);
        put32(t + 24, 1);
        const char an[8] = {'a','u','d',':','u',0,0,0};
        for (u32 k = 0; k < 8; k++) t[32 + k] = (u8)an[k];
    }
    if (svcSendSyncRequest(host_sm) == 0) {
        const u8* ans = is_tipc ? 0 : payload(t, "SFCO");
        const u32 said = is_tipc ? shortResult(t) : (ans ? rd32(ans + 8) : 1u);
        if (!said && (rd32(t + 4) >> 31)) {
            const u32 d = rd32(t + 8);
            const u32 off = 12 + ((d & 1) ? 8 : 0) + 4 * ((d >> 1) & 15);
            if (((d >> 5) & 15) >= 1 && off + 4 <= 0x100) audu_h = rd32(t + off);
        }
    }
    if (audu_h) {
        zero(t, 0x100);
        put32(t, 4);
        put32(t + 4, 8);
        put32(t + 16, 0x49434653u);
        put32(t + 24, bridge_cmd);
        if (svcSendSyncRequest(audu_h) == 0) {
            const u8* ans = payload(t, "SFCO");
            const u32 said = ans ? rd32(ans + 8) : 1u;
            if (!said && (rd32(t + 4) >> 31)) {
                const u32 d = rd32(t + 8);
                const u32 off = 12 + ((d & 1) ? 8 : 0) + 4 * ((d >> 1) & 15);
                if (((d >> 5) & 15) >= 1 && off + 4 <= 0x100) {
                    *out_h = rd32(t + off);
                    ok = (*out_h != 0);
                }
            }
        }
        svcCloseHandle(audu_h);
    }
    for (u32 k = 0; k < 0x100; k++) t[k] = saved_tls[k];
    return ok;
}

/// What such a service says when it has nothing, where "done" is wrong:
/// bcat's file or folder isn't there; nifm's offline request failed cleanly.
static u32 stoodResult(const char* service, int first, u32 cmd, u32 in_bytes, int reads) {
    if (starts(service, "bcat") && !first && in_bytes >= 0x40 && !reads) return 0x147a;
    if (starts(service, "nifm") && !first && cmd == 1) return 0x1686Eu;  // nifm::ResultNoInternet
    return 0;
}
/// Probes sm: directly (raw svcSendSyncRequest, preserving TLS) to check whether
/// the running Host allows any lower-privilege alternative form (e.g. nifm:u for
/// nifm:a). If found, closes the temporary handle and returns 1 so the SDK falls
/// back to the real Host service instead of getting a stand-in.
__attribute__((noinline)) static int hostHasAltForm(u32 sm_h, int is_tipc, const char* name, char out_alt[9]) {
    out_alt[0] = 0;
    u32 stem = 0;
    while (stem < 8 && name[stem] && name[stem] != ':') stem++;
    if (!stem) return 0;
    static const char* const alts[] = {"", ":u", ":user", ":app", ":u0", ":u1", ":su", ":sc", ":c"};
    u8* t = tls();
    u8 saved_tls[0x100];
    for (u32 k = 0; k < 0x100; k++) saved_tls[k] = t[k];
    int found = 0;
    for (u32 a = 0; a < sizeof alts / sizeof *alts && !found; a++) {
        char cand[9] = {0};
        u32 n = 0;
        for (; n < stem; n++) cand[n] = name[n];
        for (const char* e = alts[a]; *e && n < 9; e++) cand[n++] = *e;
        if (n > 8 || same8(cand, name)) continue;
        zero(t, 0x100);
        if (is_tipc) {
            put32(t, 17);          // TIPC GetServiceHandle
            put32(t + 4, 2);       // 2 data words (8-byte name)
            for (u32 k = 0; k < 8; k++) t[8 + k] = (u8)cand[k];
        } else {
            put32(t, 4);           // CMIF Request
            put32(t + 4, 10);      // 4 pad + 4 SFCI hdr + 2 name words
            put32(t + 16, 0x49434653u);
            put32(t + 24, 1);      // GetServiceHandle
            for (u32 k = 0; k < 8; k++) t[32 + k] = (u8)cand[k];
        }
        if (svcSendSyncRequest(sm_h) == 0) {
            const u8* ans = is_tipc ? 0 : payload(t, "SFCO");
            const u32 said = is_tipc ? shortResult(t) : (ans ? rd32(ans + 8) : 1u);
            if (!said) {
                if (rd32(t + 4) >> 31) {
                    const u32 d = rd32(t + 8);
                    const u32 off = 12 + ((d & 1) ? 8 : 0) + 4 * ((d >> 1) & 15);
                    if (((d >> 5) & 15) >= 1 && off + 4 <= 0x100) svcCloseHandle(rd32(t + off));
                }
                for (u32 k = 0; k < 9; k++) out_alt[k] = cand[k];
                found = 1;
            }
        }
    }
    for (u32 k = 0; k < 0x100; k++) t[k] = saved_tls[k];
    return found;
}

/// Builds a valid 0x58-byte nn::mii::CharInfo (passes nn::mii::CharInfo::Verify)
/// for IDatabaseService::BuildRandom (cmd 6) and BuildDefault (cmd 7).
static void miiMakeValidCharInfo(u8 out[0x58]) {
    static u32 seq;
    const u32 id = __atomic_fetch_add(&seq, 1, __ATOMIC_RELAXED) + 1;
    zero(out, 0x58);
    /* Valid non-zero RFC-4122 UUIDv4 create_id (0x00..0x0F) */
    put32(out + 0x00, 0x4B560000u | (id & 0xFFFFu));
    put32(out + 0x04, 0x40001337u | ((id >> 16) & 0xFFFFu));
    put32(out + 0x08, 0x80005EEDu ^ (id * 2654435761u));
    put32(out + 0x0C, 0x2026A5A5u + id);
    /* UTF-16LE nickname "Mii" (0x10..0x25) */
    out[0x10] = 'M'; out[0x12] = 'i'; out[0x14] = 'i';
    out[0x26] = 0;            /* font_region = Standard */
    out[0x27] = (u8)(id % 12);/* favorite_color (0..11) */
    out[0x28] = (u8)(id & 1); /* gender (0=Male, 1=Female) */
    out[0x29] = 64;           /* height (0..127) */
    out[0x2A] = 64;           /* build (0..127) */
    out[0x2B] = 0;            /* type (0=Normal) */
    out[0x2C] = 0;            /* region_move */
    out[0x2D] = 0;            /* faceline_type (0..11) */
    out[0x2E] = (u8)(id % 6); /* faceline_color (0..9) */
    out[0x2F] = 0;            /* faceline_wrinkle */
    out[0x30] = 0;            /* faceline_make */
    out[0x31] = 33;           /* hair_type */
    out[0x32] = 8;            /* hair_color (standard black) */
    out[0x33] = 0;            /* hair_flip */
    out[0x34] = 2;            /* eye_type */
    out[0x35] = 8;            /* eye_color */
    out[0x36] = 4;            /* eye_scale (0..7) */
    out[0x37] = 3;            /* eye_aspect (0..6) */
    out[0x38] = 4;            /* eye_rotate (0..7) */
    out[0x39] = 2;            /* eye_x (0..12) */
    out[0x3A] = 12;           /* eye_y (0..18) */
    out[0x3B] = 6;            /* eyebrow_type */
    out[0x3C] = 8;            /* eyebrow_color */
    out[0x3D] = 4;            /* eyebrow_scale (0..8) */
    out[0x3E] = 3;            /* eyebrow_aspect (0..6) */
    out[0x3F] = 6;            /* eyebrow_rotate (0..11) */
    out[0x40] = 2;            /* eyebrow_x (0..12) */
    out[0x41] = 10;           /* eyebrow_y (3..18) */
    out[0x42] = 1;            /* nose_type */
    out[0x43] = 4;            /* nose_scale (0..8) */
    out[0x44] = 9;            /* nose_y (0..18) */
    out[0x45] = 23;           /* mouth_type */
    out[0x46] = 19;           /* mouth_color */
    out[0x47] = 4;            /* mouth_scale (0..8) */
    out[0x48] = 3;            /* mouth_aspect (0..6) */
    out[0x49] = 13;           /* mouth_y (0..18) */
    out[0x4A] = 8;            /* beard_color */
    out[0x4B] = 0;            /* beard_type */
    out[0x4C] = 0;            /* mustache_type */
    out[0x4D] = 4;            /* mustache_scale (0..8) */
    out[0x4E] = 10;           /* mustache_y (0..16) */
    out[0x4F] = 0;            /* glass_type */
    out[0x50] = 8;            /* glass_color */
    out[0x51] = 4;            /* glass_scale (0..7) */
    out[0x52] = 10;           /* glass_y (0..20) */
    out[0x53] = 0;            /* mole_type */
    out[0x54] = 4;            /* mole_scale (0..8) */
    out[0x55] = 2;            /* mole_x (0..16) */
    out[0x56] = 20;           /* mole_y (0..30) */
    out[0x57] = 0;
}

/// Services that answer numbers and never objects: sockets (the network is
/// down, except what needs none), name lookups (no such host), nsd, mii: child DB.
static int stoodPlain(const char* service, int first, u32 cmd, u32* out0, u32* out1) {
    *out0 = *out1 = 0;
    if (starts(service, "mii:") && !first) {
        if (cmd == 19) *out0 = 1;  // GetInterfaceVersion
        return 1;                  // IsUpdated/IsFullDatabase/GetCount/Get/BuildRandom/BuildDefault/SetInterfaceVersion
    }
    if (starts(service, "nifm") && !first) {
        if (cmd == 0) { *out0 = 1; return 1; }  // IRequest::GetRequestState -> 1 (Error/Offline)
        if (cmd == 1) return 1;                 // IRequest::GetResult -> 0x1686E
    }
    if ((starts(service, "nfp:") || starts(service, "nfc:")) && !first) {
        if (cmd == 1) { *out0 = 1; return 1; }  // GetState -> Initialized
        if (cmd == 2 || cmd == 3) return 1;     // GetDeviceState / ListDevices -> 0
    }
    if (starts(service, "bcat") && !first && cmd == 2) {
        *out0 = 1;  // IsDone -> true
        return 1;
    }
    if (starts(service, "bsd")) {
        static u32 events;
        switch (cmd) {
        case 0: case 1: case 28: case 32: case 33: case 36:
        case 19: case 20: case 21: case 22: case 23: case 26:
            break;
        case 31: *out0 = 100 + (__atomic_fetch_add(&events, 1, __ATOMIC_RELAXED) & 0xFFF); break;
        case 24: *out0 = 8; break;
        case 25: *out0 = 0xFFFFFFFFu, *out1 = 35; break;
        case 5: case 6: svcSleepThread(20000000); break;
        default: *out0 = 0xFFFFFFFFu, *out1 = 50;
        }
        return 1;
    }
    if (starts(service, "sfdnsres")) {
        *out0 = 1;
        return 1;
    }
    return starts(service, "nsd");
}

/// A request on one of the module's sessions, answered in place. As in
/// nx2-relink: the first four answers to each command carry a handle of
/// either kind (a command that hands back a session or an event is asked
/// once or a few times; an SDK that expects none leaves them be), a domain
/// is given a new object's number, and a request that reads is answered
/// with nothing read.
static u32 standinAnswer(u8* m, u32 h) {
    const u16 packed = __atomic_load_n(&stood_of[h & 1023], __ATOMIC_ACQUIRE);
    const u32 kind = (u32)(packed >> 8), index = (u32)(packed & 0xFFu) % STOOD;
    const char* service = stood[index].name;
    const u32 type = rd32(m) & 0xFFFF;
    const u8* q = payload(m, "SFCI");
    const int tipc = !q && type >= 16;
    const int domain = !tipc && kind == 'd', control = !tipc && (type == 5 || type == 7);
    const u32 cmd = q ? rd32(q + 8) : tipc ? type - 16 : ~0u;
    if (type == 2 || type == 15) return 0xF601;  // closed
    u32 copy = 0, move = 0, word = 0, object = 0, result = 0, out0 = 0, out1 = 0;
    const u8* dom0 = domain && q && q - m >= 16 ? q - 16 : 0;
    const int first0 = dom0 ? rd32(dom0 + 4) == 0x100 : kind == 'n';
    const int plain = !control && stoodPlain(service, first0, cmd, &out0, &out1);
    if (control) {
        if (cmd == 0) word = 0x100, stoodSet(h, 'd', index);
        else if (cmd == 1 || cmd == 2 || cmd == 4) move = stoodHandle();
        else if (cmd == 3) word = 0xFFFF;
    } else {
        u8* calls = &stood[index].calls[cmd & 255];
        const u32 w0 = rd32(m), w1 = rd32(m + 4);
        const int reads = (w0 >> 24 & 15) || (w0 >> 28 & 15) || (w1 >> 10 & 15);
        const u32 in_bytes = dom0 ? (u32)dom0[2] | (u32)dom0[3] << 8
                           : q ? (w1 & 0x3FF) * 4 - (u32)(q - m - 8)
                           : tipc ? (w1 & 0x3FF) * 4 : 0;
        result = stoodResult(service, first0, cmd, in_bytes, reads);
        if (standinDebug.debug_log) dbgLogIpc(service, cmd, domain, first0, result);
        if (domain && !reads && !result && !plain)
            object = 0x100 * (2 + (__atomic_fetch_add(&stood_objects, 1, __ATOMIC_RELAXED) & 0x3FFF));
        if (!reads && !result && !plain) {
            u8 prev = __atomic_load_n(calls, __ATOMIC_RELAXED);
            while (prev < 4) {
                if (__atomic_compare_exchange_n(calls, &prev, (u8)(prev + 1), 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
                    copy = stoodHandle();
                    if (!domain) move = stoodHandle();
                    break;
                }
            }
        }
    }
    if (copy) stoodSet(copy, 's', index);
    if (move) stoodSet(move, control ? (domain ? 'd' : 'n') : 's', index);
    zero(m, 0x100);
    u32 o = 8;
    if (copy || move) {
        put32(m + 8, (copy ? 1u : 0) << 1 | (move ? 1u : 0) << 5);
        o = 12;
        if (copy) put32(m + o, copy), o += 4;
        if (move) put32(m + o, move), o += 4;
    }
    const int mii_charinfo = !control && starts(service, "mii:") && !first0 && (cmd == 6 || cmd == 7);
    if (tipc) {
        put32(m + o, result);
        if (plain) put32(m + o + 4, out0), put32(m + o + 8, out1);
    } else {
        u8* d = m + ((o + 15) & ~15u);
        if (domain && !control) put32(d, object ? 1 : 0), d += 16;
        put32(d, 0x4F434653), put32(d + 8, result);
        if (mii_charinfo) {
            miiMakeValidCharInfo(d + 16);
        } else {
            put32(d + 16, control ? word : plain ? out0 : object);
            if (plain) put32(d + 20, out1);
        }
    }
    put32(m + 4, ((copy || move) ? 0x80000000u : 0) | (0xF0 - o) / 4);
    return 0;
}

/// A request sent to the kernel. When it asked SM for a service (in either
/// form) and SM refused it, the answer is made over into a session of the
/// module's, if the service is one to stand in for.
/// Also tracks real aoc:u handles when AOC/Upgrade Pack redirection is active.
#define AOC_MAX STANDIN_AOC_MAX
#define AOC_SYNTH_HANDLE    0x52000001u
#define AOC_EVENT_HANDLE    0x52000002u
#define HST_STORAGE_HANDLE  0x52000010u
#define HST_ACCESSOR_HANDLE 0x52000011u
#define HST_SYNTH_HANDLE(h) ((u32)(h) >= 0x52000001u && (u32)(h) <= 0x5200001Fu)

static u32 app_oe_handles[4];
static u32 app_proxy_handles[4];
static u32 app_fn_handles[8];
static u32 app_oe_count;
static u32 app_proxy_count;
static u32 app_fn_count;
static u8  app_lock;
static u8  auto_logo_sent;

static void htrackAdd(u32* arr, u32 cap, u32* cnt, u32 h) {
    if (!h) return;
    while (__atomic_test_and_set(&app_lock, __ATOMIC_ACQUIRE)) svcSleepThread(0);
    int empty = -1;
    for (u32 k = 0; k < cap; k++) {
        if (arr[k] == h) { empty = -2; break; }
        if (!arr[k] && empty < 0) empty = (int)k;
    }
    if (empty >= 0) {
        __atomic_store_n(&arr[empty], h, __ATOMIC_RELEASE);
        __atomic_fetch_add(cnt, 1, __ATOMIC_RELEASE);
    }
    __atomic_clear(&app_lock, __ATOMIC_RELEASE);
}
static int htrackHas(const u32* arr, u32 cap, const u32* cnt, u32 h) {
    if (!h || !__atomic_load_n(cnt, __ATOMIC_ACQUIRE)) return 0;
    for (u32 k = 0; k < cap; k++)
        if (__atomic_load_n(&arr[k], __ATOMIC_ACQUIRE) == h) return 1;
    return 0;
}
static void htrackDel(u32* arr, u32 cap, u32* cnt, u32 h) {
    if (!h || !__atomic_load_n(cnt, __ATOMIC_ACQUIRE)) return;
    while (__atomic_test_and_set(&app_lock, __ATOMIC_ACQUIRE)) svcSleepThread(0);
    for (u32 k = 0; k < cap; k++) {
        if (arr[k] == h) {
            __atomic_store_n(&arr[k], 0, __ATOMIC_RELEASE);
            __atomic_fetch_sub(cnt, 1, __ATOMIC_RELEASE);
        }
    }
    __atomic_clear(&app_lock, __ATOMIC_RELEASE);
}
static u32 extractFirstMoveHandle(const u8* m) {
    if (!(rd32(m + 4) >> 31)) return 0;
    const u32 d = rd32(m + 8);
    const u32 off = 12 + ((d & 1) ? 8 : 0) + 4 * ((d >> 1) & 15);
    return (((d >> 5) & 15) >= 1 && off + 4 <= 0x100) ? rd32(m + off) : 0;
}
__attribute__((used, visibility("hidden"))) volatile StandinAocBlob standinAoc = {
    STANDIN_AOC_MAGIC, 0, 0, {{0, {0}}}, {0}
};

static u32 aoc_real_handles[8];
static u32 aoc_real_count;
static u8 aoc_lock;
static void aocTrackAdd(u32 h) {
    if (!h) return;
    while (__atomic_test_and_set(&aoc_lock, __ATOMIC_ACQUIRE)) svcSleepThread(0);
    int empty = -1;
    for (u32 k = 0; k < 8; k++) {
        if (aoc_real_handles[k] == h) { empty = -2; break; }
        if (!aoc_real_handles[k] && empty < 0) empty = (int)k;
    }
    if (empty >= 0) {
        __atomic_store_n(&aoc_real_handles[empty], h, __ATOMIC_RELEASE);
        __atomic_fetch_add(&aoc_real_count, 1, __ATOMIC_RELEASE);
    }
    __atomic_clear(&aoc_lock, __ATOMIC_RELEASE);
}
static int aocTrackHas(u32 h) {
    if (!h || !__atomic_load_n(&aoc_real_count, __ATOMIC_ACQUIRE)) return 0;
    for (u32 k = 0; k < 8; k++)
        if (__atomic_load_n(&aoc_real_handles[k], __ATOMIC_ACQUIRE) == h) return 1;
    return 0;
}
static void aocTrackDel(u32 h) {
    if (!h || !__atomic_load_n(&aoc_real_count, __ATOMIC_ACQUIRE)) return;
    while (__atomic_test_and_set(&aoc_lock, __ATOMIC_ACQUIRE)) svcSleepThread(0);
    for (u32 k = 0; k < 8; k++) {
        if (aoc_real_handles[k] == h) {
            __atomic_store_n(&aoc_real_handles[k], 0, __ATOMIC_RELEASE);
            __atomic_fetch_sub(&aoc_real_count, 1, __ATOMIC_RELEASE);
        }
    }
    __atomic_clear(&aoc_lock, __ATOMIC_RELEASE);
}

static u32 sendReal(u8* m, u64 size, u32 h, int user_buffer) {
    const u32 type = rd32(m) & 0xFFFF;
    const u8* q = payload(m, "SFCI");
    char name[9] = {0};
    int asks = 0;
    if (!q && type == 17) {  // TIPC: sm's GetServiceHandle, the name at the eighth byte
        asks = 1;
        for (u32 k = 0; k < 8; k++) name[k] = (char)m[8 + k];
    } else if (q && (type == 4 || type == 6) && rd32(q + 8) == 1 && q + 24 <= m + 0x100) {
        asks = 1;
        for (u32 k = 0; k < 8; k++) name[k] = (char)q[16 + k];
    }
    const u32 req_cmd = q ? rd32(q + 8) : (type >= 16 ? type - 16 : 0);
    const u32 req_arg0 = (q && q + 20 <= m + 0x100) ? rd32(q + 16) : 0;
    const u32 rc = user_buffer ? svcSendSyncRequestWithUserBuffer(m, size, h) : svcSendSyncRequest(h);
    if (rc) {
        if (standinDebug.debug_log && type != 2 && type != 15) dbgLogSvcErr("SVC_ERR", h, req_cmd, rc);
        return rc;
    }
    int valid_sm_name = 0;
    if (asks && name[0]) {
        valid_sm_name = 1;
        for (u32 k = 0; k < 8; k++) {
            if (name[k] && (name[k] < 0x20 || name[k] >= 0x7F)) { valid_sm_name = 0; break; }
            if (!name[k]) {
                for (u32 j = k + 1; j < 8; j++) if (name[j]) valid_sm_name = 0;
                break;
            }
        }
    }
    if (!valid_sm_name) {
        if (standinHost.active) {
            if (req_cmd == 0 && htrackHas(app_oe_handles, 4, &app_oe_count, h)) {
                const u32 nh = extractFirstMoveHandle(m);
                if (nh) htrackAdd(app_proxy_handles, 4, &app_proxy_count, nh);
            } else if (req_cmd == 20 && htrackHas(app_proxy_handles, 4, &app_proxy_count, h)) {
                const u32 nh = extractFirstMoveHandle(m);
                if (nh) htrackAdd(app_fn_handles, 8, &app_fn_count, nh);
            }
            /* Auto-discover IApplicationFunctions opened by sdk before standinInit():
             * PopLaunchParameter(cmd=1, kind=2) returning am::ResultNoData (0x480) on StartupUserAccount=0 Hosts! */
            if (req_cmd == 1 && req_arg0 == 2u && (type == 4 || type == 6) &&
                (standinHost.flags & HST_FLAG_HAS_UID)) {
                const u8* ans = payload(m, "SFCO");
                if (ans && rd32(ans + 8) == 0x00000480u) {
                    const int is_dom = (ans >= m + 32);
                    htrackAdd(app_fn_handles, 8, &app_fn_count, h);
                    if (standinDebug.debug_log) dbgLogSm("SYNTH_UID", "appletOE", is_dom ? "autoPopDom" : "autoPopPlain");
                    if (is_dom) saveAnswerDomain(m, 0, 0, 0, HST_STORAGE_HANDLE);
                    else saveAnswerPlain(m, 0, HST_STORAGE_HANDLE);
                    return rc;
                }
            }
        }
        if (standinDebug.debug_log) {
            u32 res = 0;
            if (type == 4 || type == 6) {
                const u8* ans = payload(m, "SFCO");
                if (ans) res = rd32(ans + 8);
            } else if (!q && type >= 16) {
                res = shortResult(m);
            }
            if (res && res != 0x1015) dbgLogHostErr(h, req_cmd, res);
        }
        return rc;
    }
    const u8* answer = payload(m, "SFCO");
    const u32 said = q ? (answer ? rd32(answer + 8) : 0) : shortResult(m);
    if (!said && same8(name, "appletOE")) {
        const u32 aoh = extractFirstMoveHandle(m);
        if (aoh) htrackAdd(app_oe_handles, 4, &app_oe_count, aoh);
    }
    if (!said && (standinHost.flags & HST_FLAG_AUTO_LOGO) &&
        (same8(name, "hid") || same8(name, "aud:u")) &&
        nnOeFinishStartupLogo && !__atomic_load_n(&auto_logo_sent, __ATOMIC_RELAXED)) {
        if (!__atomic_test_and_set(&auto_logo_sent, __ATOMIC_ACQ_REL)) {
            u8* t = tls();
            u8 saved_tls[0x100];
            for (u32 k = 0; k < 0x100; k++) saved_tls[k] = t[k];
            nnOeFinishStartupLogo();
            for (u32 k = 0; k < 0x100; k++) t[k] = saved_tls[k];
            if (standinDebug.debug_log) dbgLogSm("AUTO_LOGO", name, "FinishStartupLogo");
        }
    }
    if (standinDebug.debug_log) {
        if (!said) {
            dbgInstallHandlersOnce();
            dbgLogSm("OK", name, 0);
            if (rd32(m + 4) >> 31) {
                const u32 d = rd32(m + 8);
                const u32 off = 12 + ((d & 1) ? 8 : 0) + 4 * ((d >> 1) & 15);
                if (((d >> 5) & 15) >= 1 && off + 4 <= 0x100) dbgTrackHandle(rd32(m + off), name);
            }
        } else if (said != 0x1015) {
            char hex[16];
            u32 hp = dbgPutHex(hex, 0, sizeof hex, said);
            hex[hp] = 0;
            dbgLogSm("ERR", name, hex);
        }
    }
    if (standinAoc.active && same8(name, "aoc:u")) {
        if (!said) {
            /* Extract move handle returned by sm::GetServiceHandle */
            if (rd32(m + 4) >> 31) {
                const u32 d = rd32(m + 8);
                const u32 off = 12 + ((d & 1) ? 8 : 0) + 4 * ((d >> 1) & 15);
                if (((d >> 5) & 15) >= 1 && off + 4 <= 0x100) aocTrackAdd(rd32(m + off));
            }
            return rc;
        }
        if (said == 0x1015) {
            zero(m, 0x100);
            put32(m + 8, 1u << 5), put32(m + 12, AOC_SYNTH_HANDLE);
            if (q) put32(m + 4, 0x80000000u | 8), put32(m + 16, 0x4F434653);
            else put32(m + 4, 0x80000000u | 1);
            return rc;
        }
    }
    if (said != 0x1015) return rc;
    for (u32 k = 0; k < 8; k++)
        if (name[k] && (name[k] < 0x20 || name[k] >= 0x7F)) return rc;
    if (!name[0]) return rc;

    /* Tier 1a: check if Host itself permits a lower-privilege alt form */
    if (otherFormLikely(name)) {
        char alt[9] = {0};
        if (hostHasAltForm(h, !q, name, alt)) {
            if (standinDebug.debug_log) dbgLogSm("SKIP_ALT", name, alt);
            return rc;
        }
    }

    /* Tier 1b: Switch 2 aud:u cross-bridge for legacy audin:u/audout:u/audren:u */
    {
        u32 bridged = 0;
        if (audBridgeOpen(h, !q, name, &bridged)) {
            if (standinDebug.debug_log) {
                dbgLogSm("BRIDGE", name, "aud:u");
                dbgTrackHandle(bridged, name);
            }
            zero(m, 0x100);
            put32(m + 8, 1u << 5), put32(m + 12, bridged);
            if (q) put32(m + 4, 0x80000000u | 8), put32(m + 16, 0x4F434653);
            else put32(m + 4, 0x80000000u | 1);
            return rc;
        }
    }

    /* Tier 2 (BEFORE neverStood): allowlisted offline/hardware real escalation via HEN SM */
    if ((standinHost.flags & HST_FLAG_HEN_SM) && hen_sm_handle != INVALID_HANDLE && henSmAllowed(name)) {
        u32 real_h = 0;
        if (henSmOpen(name, &real_h)) {
            if (standinDebug.debug_log) {
                dbgLogSm("ESCALATED", name, "hen_sm");
                dbgTrackHandle(real_h, name);
            }
            zero(m, 0x100);
            put32(m + 8, 1u << 5), put32(m + 12, real_h);
            if (q) put32(m + 4, 0x80000000u | 8), put32(m + 16, 0x4F434653);
            else put32(m + 4, 0x80000000u | 1);
            return rc;
        }
    }

    if (neverStood(name)) {
        if (standinDebug.debug_log) dbgLogSm("SKIP_CORE", name, 0);
        return rc;
    }

    u32 index = __atomic_load_n(&stood_count, __ATOMIC_RELAXED);
    int claimed = 0;
    while (index < STOOD) {
        if (__atomic_compare_exchange_n(&stood_count, &index, index + 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
            claimed = 1;
            break;
        }
    }
    if (!claimed) {
        if (standinDebug.debug_log) dbgLogSm("SKIP_FULL", name, 0);
        return rc;
    }
    if (standinDebug.debug_log) dbgLogSm("STOOD", name, 0);
    for (u32 k = 0; k < 9; k++) stood[index].name[k] = name[k];
    const u32 mine = stoodHandle();
    stoodSet(mine, 'n', index);
    // SM's answer as the SDK asked: a handle, and "done".
    zero(m, 0x100);
    put32(m + 8, 1u << 5), put32(m + 12, mine);
    if (q) put32(m + 4, 0x80000000u | 8), put32(m + 16, 0x4F434653);
    else put32(m + 4, 0x80000000u | 1);
    return rc;
}

// ---- the game's saves on the SD card ---------------------------------------
// A game run in another title's place saves into that title's saves, which a
// tool then has to swap with the game's own at every start. With a folder
// written here by the tool that installs the module (standinSaves.dir, an SD
// path: the game's slot of saves, one folder per user in it), the game's own
// account saves are served from that folder instead, and the title's saves
// are never touched.
//
// The SD card is opened at start through HEN (a game's description has no SD
// permission; RO gives an attached module a HEN session, and HEN a clone of
// its file system root). Then a request to open the account save of a user
// (fsp-srv OpenSaveDataFileSystem, 51, or its read-only form, 53) is answered
// here with a file system of the module's own. What the game asks of it is
// sent on to the SD card's file system with "<dir>/<user id>" put before each
// path; the files and directories the card hands back are the card's own, so
// reads and writes go straight to it. Whether the SDK speaks to fsp-srv as a
// domain (objects are numbers in one session) or not (objects are sessions) is
// told from each request, and both are served.
//
// Other save data (device, cache, BCAT, temporary, another program's) and
// everything else go to fsp-srv as before. The tool no longer swaps the
// saves when it sets a folder, so the module must not let the game reach the
// title's own: when a folder is set and the SDK's calls couldn't be patched,
// the game is ended as it starts (standinInit); when the card can't be
// opened, the account save is answered "not there".
__attribute__((used, visibility("hidden"))) volatile StandinSaveBlob standinSaves = {
    STANDIN_SAVE_MAGIC, {0}, 0
};

#define SAVE_HANDLE(h) (((u32)(h) & 0xFFFF0000u) == 0x50000000u)
#define SAVE_OBJECT(id) (((u32)(id) & 0xFFFF0000u) == 0x4E580000u)
#define SAVE_SLOTS 192
#define SAVE_USERS 16
#define SAVE_NONE 0x7D402u  // 2002-1002, the file system's "not there"
#define SFCI 0x49434653u
#define SFCO 0x4F434653u
enum { SaveFree, SaveFs, SaveObject, SaveAocStorage };
static struct {
    u8 kind;
    u8 user;
    Handle real;  // SaveObject / SaveAocStorage: the card's file or directory
    u64 file_size;
} save_slots[SAVE_SLOTS];
static struct {
    u64 lo, hi;
    u8 ready;            // its folder is on the card
    char prefix[0x230];  // "<dir>/<user id|device|temp|cache>"
} save_users[SAVE_USERS];
static u32 save_user_count;
static u32 save_domain_active;  // count of open 0x4E58xxxx domain objects (fast-path guard)
static Handle save_sd;  // the SD card's file system
static int save_state;  // 0: no folder set; 1: served; 2: a folder set, and the card not reached
static int aoc_sd_ok;   // 1: save_sd is open and usable for AOC/S2E storage images
static u8 save_lock;

static void saveTake(void) {
    // (a moment's sleep after a few tries: a yield alone never lets a thread of lower priority on the same core go on)
    for (u32 tries = 0; __atomic_test_and_set(&save_lock, __ATOMIC_ACQUIRE); tries++) svcSleepThread(tries < 4 ? 0 : 100000);
}
static void saveGive(void) { __atomic_clear(&save_lock, __ATOMIC_RELEASE); }
static u64 rd64(const u8* p) { return (u64)rd32(p) | (u64)rd32(p + 4) << 32; }

/// A directory made on the card; its result (there already: 2002-0002). Uses
/// the thread's message buffer: only called when the game's request in it has
/// been read.
__attribute__((noinline)) static Result saveMkdir(const char* path) {
    char p[0x301];
    u32 n = 0;
    for (; path[n] && n < sizeof p - 1; n++) p[n] = path[n];
    for (u32 k = n; k < sizeof p; k++) p[k] = 0;
    Service sd;
    serviceCreate(&sd, save_sd);
    return serviceDispatch(&sd, 2, .buffer_attrs = {SfBufferAttr_HipcPointer | SfBufferAttr_In}, .buffers = {{p, sizeof p}});
}

// ---- optional flush-immediate runtime logger (SD:/vesper/standin.log) ------
static u8 dbg_lock;
static u8 dbg_ready;
static u32 dbg_ipc_count;
static u32 dbg_err_count;
static char dbg_sm_seen[48][8];
static u32 dbg_sm_seen_count;
static struct { u32 h; char name[9]; } dbg_hmap[64];
static u32 dbg_hmap_pos;

static u32 dbgPutStr(char* dst, u32 pos, u32 cap, const char* s) {
    for (; s && *s && pos + 1 < cap; s++) dst[pos++] = *s;
    return pos;
}
static u32 dbgPutHex(char* dst, u32 pos, u32 cap, u32 v) {
    pos = dbgPutStr(dst, pos, cap, "0x");
    for (int sh = 28; sh >= 0 && pos + 1 < cap; sh -= 4)
        dst[pos++] = "0123456789abcdef"[(v >> sh) & 15];
    return pos;
}
static u32 dbgPutDec(char* dst, u32 pos, u32 cap, u32 v) {
    char tmp[12];
    u32 n = 0;
    do { tmp[n++] = (char)('0' + (v % 10)); v /= 10; } while (v && n < sizeof tmp);
    while (n > 0 && pos + 1 < cap) dst[pos++] = tmp[--n];
    return pos;
}

__attribute__((noinline)) static void dbgInitFile(void) {
    if (!save_sd || !standinDebug.log_path[0]) return;
    char p[0x301];
    u32 n = 0;
    for (; standinDebug.log_path[n] && n < 127; n++) p[n] = standinDebug.log_path[n];
    for (u32 k = n; k < sizeof p; k++) p[k] = 0;
    /* Ensure parent dir exists */
    for (u32 k = 1; k < n; k++) {
        if (p[k] == '/') {
            p[k] = 0;
            saveMkdir(p);
            p[k] = '/';
        }
    }
    Service sd;
    serviceCreate(&sd, save_sd);
    const struct { u32 option; u64 size; } make = {0, 0};
    serviceDispatch(&sd, 1, .buffer_attrs = {SfBufferAttr_HipcPointer | SfBufferAttr_In}, .buffers = {{p, sizeof p}});
    serviceDispatchIn(&sd, 0, make, .buffer_attrs = {SfBufferAttr_HipcPointer | SfBufferAttr_In}, .buffers = {{p, sizeof p}});
    dbg_ready = 1;
}

static void dbgTake(void) {
    for (u32 tries = 0; __atomic_test_and_set(&dbg_lock, __ATOMIC_ACQUIRE); tries++)
        svcSleepThread(tries < 4 ? 0 : 100000);
}
static void dbgGive(void) { __atomic_clear(&dbg_lock, __ATOMIC_RELEASE); }

__attribute__((noinline)) static void dbgAppendRaw(const char* line, u32 len) {
    if (!dbg_ready || !save_sd || !len) return;
    dbgTake();
    u8* t = tls();
    u8 saved_tls[0x100];
    for (u32 k = 0; k < 0x100; k++) saved_tls[k] = t[k];

    char p[0x301];
    u32 n = 0;
    for (; standinDebug.log_path[n] && n < 127; n++) p[n] = standinDebug.log_path[n];
    for (u32 k = n; k < sizeof p; k++) p[k] = 0;
    Service sd, file = {0};
    serviceCreate(&sd, save_sd);
    const u32 mode = FsOpenMode_Write | FsOpenMode_Append;
    if (R_SUCCEEDED(serviceDispatchIn(&sd, 8, mode,
            .buffer_attrs = {SfBufferAttr_HipcPointer | SfBufferAttr_In},
            .buffers = {{p, sizeof p}}, .out_num_objects = 1, .out_objects = &file))) {
        s64 off = 0;
        if (R_SUCCEEDED(serviceDispatchOut(&file, 4, off)) && off >= 0) {
            const struct { u32 option; u32 pad; s64 offset; u64 size; } wr = {FsWriteOption_Flush, 0, off, len};
            serviceDispatchIn(&file, 1, wr,
                .buffer_attrs = {SfBufferAttr_HipcMapAlias | SfBufferAttr_In | SfBufferAttr_HipcMapTransferAllowsNonSecure},
                .buffers = {{(void*)line, len}});
        }
        serviceClose(&file);
    }
    for (u32 k = 0; k < 0x100; k++) t[k] = saved_tls[k];
    dbgGive();
}

__attribute__((noinline)) static void dbgLogSm(const char* tag, const char* name, const char* extra) {
    if (!dbg_ready) return;
    if (tag[0] == 'O' && tag[1] == 'K') {
        int dup = 0;
        dbgTake();
        for (u32 k = 0; k < dbg_sm_seen_count; k++) {
            if (same8(name, dbg_sm_seen[k])) { dup = 1; break; }
        }
        if (!dup && dbg_sm_seen_count < 48) {
            for (u32 k = 0; k < 8; k++) dbg_sm_seen[dbg_sm_seen_count][k] = name[k];
            dbg_sm_seen_count++;
        }
        dbgGive();
        if (dup) return;
    }
    char buf[96];
    u32 p = 0;
    p = dbgPutStr(buf, p, sizeof buf, "SM ");
    p = dbgPutStr(buf, p, sizeof buf, tag);
    p = dbgPutStr(buf, p, sizeof buf, " ");
    p = dbgPutStr(buf, p, sizeof buf, name);
    if (extra && extra[0]) {
        p = dbgPutStr(buf, p, sizeof buf, " -> ");
        p = dbgPutStr(buf, p, sizeof buf, extra);
    }
    if (p + 1 < sizeof buf) buf[p++] = '\n';
    dbgAppendRaw(buf, p);
}

__attribute__((noinline)) static void dbgTrackHandle(u32 h, const char* name) {
    if (!dbg_ready || !h || !name || !name[0]) return;
    dbgTake();
    const u32 slot = (dbg_hmap_pos++) & 63u;
    dbg_hmap[slot].h = h;
    for (u32 k = 0; k < 8; k++) dbg_hmap[slot].name[k] = name[k];
    dbg_hmap[slot].name[8] = 0;
    dbgGive();
}

static void dbgLookupHandleName(u32 h, char out[9]) {
    out[0] = 0;
    dbgTake();
    for (u32 k = 0; k < 64; k++) {
        if (dbg_hmap[k].h == h) {
            for (u32 j = 0; j < 9; j++) out[j] = dbg_hmap[k].name[j];
            break;
        }
    }
    dbgGive();
}

__attribute__((noinline)) static void dbgLogBreak(const u64* r) {
    if (!dbg_ready) return;
    const u32 reason = (u32)r[0];
    const u64 addr = r[1];
    const u64 sz = r[2];
    u32 res_val = 0;
    int has_res = 0;
    if (addr && sz >= 4 && sz <= 0x100) {
        MemoryInfo mi = {0};
        u32 pg = 0;
        if (R_SUCCEEDED(svcQueryMemory(&mi, &pg, addr)) && (mi.perm & Perm_R)) {
            res_val = rd32((const volatile u8*)(uintptr_t)addr);
            has_res = 1;
        }
    }
    /* Saved trampoline frame is at (u8*)r + STANDIN_HOOK_FRAME_SIZE: [0]=caller x29, [1]=caller x30 (LR) */
    const u64* tf = (const u64*)((const u8*)r + STANDIN_HOOK_FRAME_SIZE);
    u64 fp = tf[0];
    u64 lr0 = tf[1];
    char buf[220];
    u32 p = 0;
    p = dbgPutStr(buf, p, sizeof buf, "BREAK rsn=");
    p = dbgPutHex(buf, p, sizeof buf, reason);
    if (has_res) {
        const u32 mod = res_val & 0x1FFu;
        const u32 desc = (res_val >> 9) & 0x1FFFu;
        p = dbgPutStr(buf, p, sizeof buf, " res=");
        p = dbgPutHex(buf, p, sizeof buf, res_val);
        p = dbgPutStr(buf, p, sizeof buf, " (");
        p = dbgPutDec(buf, p, sizeof buf, 2000u + mod);
        p = dbgPutStr(buf, p, sizeof buf, "-");
        p = dbgPutDec(buf, p, sizeof buf, desc);
        p = dbgPutStr(buf, p, sizeof buf, ")");
    }
    /* Walk up to 4 frames and log module-relative offsets (strip ARMv8.3 PAC bits) */
    u64 cur_lr = lr0 & 0x0000FFFFFFFFFFFFull;
    for (u32 f = 0; f < 4 && cur_lr; f++) {
        MemoryInfo mi = {0};
        u32 pg = 0;
        if (R_SUCCEEDED(svcQueryMemory(&mi, &pg, cur_lr)) && (mi.perm & Perm_X)) {
            p = dbgPutStr(buf, p, sizeof buf, " f");
            p = dbgPutDec(buf, p, sizeof buf, f);
            p = dbgPutStr(buf, p, sizeof buf, "=");
            p = dbgPutHex(buf, p, sizeof buf, (u32)(cur_lr - mi.addr));
            p = dbgPutStr(buf, p, sizeof buf, "/");
            p = dbgPutHex(buf, p, sizeof buf, (u32)(mi.size >> 12));
        }
        if (!fp || (fp & 7)) break;
        MemoryInfo fmi = {0};
        u32 fpg = 0;
        if (R_FAILED(svcQueryMemory(&fmi, &fpg, fp)) || !(fmi.perm & Perm_R) || fp + 16 > fmi.addr + fmi.size) break;
        const u64* pair = (const u64*)(uintptr_t)fp;
        fp = pair[0];
        cur_lr = pair[1] & 0x0000FFFFFFFFFFFFull;
    }
    if (p + 1 < sizeof buf) buf[p++] = '\n';
    dbgAppendRaw(buf, p);
}

__attribute__((noinline)) static void dbgLogAbortBrk(const u64* r) {
    if (!dbg_ready) return;
    const u32 w19 = (u32)r[18];  /* x19 saved at [sp, #0x90] in hooks.s = AbortImpl nn::Result */
    const u32 w0 = (u32)r[0];
    const u64* tf = (const u64*)((const u8*)r + STANDIN_HOOK_FRAME_SIZE);
    u64 fp = tf[0];
    u64 cur_lr = tf[1] & 0x0000FFFFFFFFFFFFull;
    char buf[240];
    u32 p = 0;
    p = dbgPutStr(buf, p, sizeof buf, "ABORT_BRK res=");
    p = dbgPutHex(buf, p, sizeof buf, w19);
    p = dbgPutStr(buf, p, sizeof buf, " (");
    p = dbgPutDec(buf, p, sizeof buf, 2000u + (w19 & 0x1FFu));
    p = dbgPutStr(buf, p, sizeof buf, "-");
    p = dbgPutDec(buf, p, sizeof buf, (w19 >> 9) & 0x1FFFu);
    p = dbgPutStr(buf, p, sizeof buf, ") w0=");
    p = dbgPutHex(buf, p, sizeof buf, w0);
    for (u32 f = 0; f < 5 && (cur_lr || fp); f++) {
        if (cur_lr) {
            MemoryInfo mi = {0};
            u32 pg = 0;
            if (R_SUCCEEDED(svcQueryMemory(&mi, &pg, cur_lr)) && (mi.perm & Perm_X)) {
                p = dbgPutStr(buf, p, sizeof buf, " f");
                p = dbgPutDec(buf, p, sizeof buf, f);
                p = dbgPutStr(buf, p, sizeof buf, "=");
                p = dbgPutHex(buf, p, sizeof buf, (u32)(cur_lr - mi.addr));
                p = dbgPutStr(buf, p, sizeof buf, "/");
                p = dbgPutHex(buf, p, sizeof buf, (u32)(mi.size >> 12));
            }
        }
        if (!fp || (fp & 7)) break;
        MemoryInfo fmi = {0};
        u32 fpg = 0;
        if (R_FAILED(svcQueryMemory(&fmi, &fpg, fp)) || !(fmi.perm & Perm_R) || fp + 16 > fmi.addr + fmi.size) break;
        const u64* pair = (const u64*)(uintptr_t)fp;
        fp = pair[0];
        cur_lr = pair[1] & 0x0000FFFFFFFFFFFFull;
    }
    if (p + 1 < sizeof buf) buf[p++] = '\n';
    dbgAppendRaw(buf, p);
}

__attribute__((noinline)) static void dbgLogExit(const u64* r) {
    if (!dbg_ready) return;
    const u64* tf = (const u64*)((const u8*)r + STANDIN_HOOK_FRAME_SIZE);
    u64 fp = tf[0];
    u64 cur_lr = tf[1] & 0x0000FFFFFFFFFFFFull;
    char buf[180];
    u32 p = 0;
    p = dbgPutStr(buf, p, sizeof buf, "EXIT_PROC");
    for (u32 f = 0; f < 4 && cur_lr; f++) {
        MemoryInfo mi = {0};
        u32 pg = 0;
        if (R_SUCCEEDED(svcQueryMemory(&mi, &pg, cur_lr)) && (mi.perm & Perm_X)) {
            p = dbgPutStr(buf, p, sizeof buf, " f");
            p = dbgPutDec(buf, p, sizeof buf, f);
            p = dbgPutStr(buf, p, sizeof buf, "=");
            p = dbgPutHex(buf, p, sizeof buf, (u32)(cur_lr - mi.addr));
            p = dbgPutStr(buf, p, sizeof buf, "/");
            p = dbgPutHex(buf, p, sizeof buf, (u32)(mi.size >> 12));
        }
        if (!fp || (fp & 7)) break;
        MemoryInfo fmi = {0};
        u32 fpg = 0;
        if (R_FAILED(svcQueryMemory(&fmi, &fpg, fp)) || !(fmi.perm & Perm_R) || fp + 16 > fmi.addr + fmi.size) break;
        const u64* pair = (const u64*)(uintptr_t)fp;
        fp = pair[0];
        cur_lr = pair[1] & 0x0000FFFFFFFFFFFFull;
    }
    if (p + 1 < sizeof buf) buf[p++] = '\n';
    dbgAppendRaw(buf, p);
}

__attribute__((noinline)) static void dbgLogPort(const char* name, u32 rc) {
    if (!dbg_ready || !name || !name[0]) return;
    char buf[96];
    u32 p = 0;
    p = dbgPutStr(buf, p, sizeof buf, "PORT ");
    for (u32 k = 0; k < 16 && name[k] >= 0x20 && name[k] < 0x7F && p + 1 < sizeof buf; k++) buf[p++] = name[k];
    p = dbgPutStr(buf, p, sizeof buf, " rc=");
    p = dbgPutHex(buf, p, sizeof buf, rc);
    if (p + 1 < sizeof buf) buf[p++] = '\n';
    dbgAppendRaw(buf, p);
}

static u8 dbg_exc_stack[0x4000] __attribute__((aligned(4096)));
static u8 dbg_exc_info[0x400] __attribute__((aligned(16)));
static u64 dbg_abort_holder[16] __attribute__((aligned(16)));
static u64 dbg_sdk_abort_holder[16] __attribute__((aligned(16)));
static u32 dbg_handlers_done;

static u32 dbgPutAddrMod(char* dst, u32 pos, u32 cap, u64 raw_addr) {
    const u64 addr = raw_addr & 0x0000FFFFFFFFFFFFull;
    MemoryInfo mi = {0};
    u32 pg = 0;
    if (addr && R_SUCCEEDED(svcQueryMemory(&mi, &pg, addr)) && (mi.perm & Perm_X)) {
        pos = dbgPutHex(dst, pos, cap, (u32)(addr - mi.addr));
        pos = dbgPutStr(dst, pos, cap, "/");
        pos = dbgPutHex(dst, pos, cap, (u32)(mi.size >> 12));
        return pos;
    }
    pos = dbgPutHex(dst, pos, cap, (u32)(addr >> 32));
    pos = dbgPutStr(dst, pos, cap, ":");
    pos = dbgPutHex(dst, pos, cap, (u32)addr);
    return pos;
}

static u32 dbgPutSafeStr(char* dst, u32 pos, u32 cap, u64 ptr, u32 max_chars) {
    const u64 p = ptr & 0x0000FFFFFFFFFFFFull;
    if (!p) return pos;
    MemoryInfo mi = {0};
    u32 pg = 0;
    if (R_FAILED(svcQueryMemory(&mi, &pg, p)) || !(mi.perm & Perm_R)) return pos;
    const u8* s = (const u8*)(uintptr_t)p;
    const u64 avail = (mi.addr + mi.size > p) ? (mi.addr + mi.size - p) : 0;
    const u32 lim = avail < max_chars ? (u32)avail : max_chars;
    for (u32 k = 0; k < lim && s[k] && pos + 1 < cap; k++) {
        const u8 c = s[k];
        if (c >= 0x20 && c < 0x7F) dst[pos++] = (char)c;
    }
    return pos;
}

static void dbgUserExceptionHandler(void* info_ptr) {
    if (!dbg_ready || !info_ptr) return;
    const u8* b = (const u8*)info_ptr;
    const u32 err_desc = rd32(b + 0x00);
    const u64 fp = rd64(b + 0xF0);
    const u64 lr = rd64(b + 0xF8);
    const u64 sp_v = rd64(b + 0x100);
    const u64 pc = rd64(b + 0x108);
    const u32 esr = rd32(b + 0x120);
    const u64 far = rd64(b + 0x128);
    char buf[320];
    u32 p = 0;
    p = dbgPutStr(buf, p, sizeof buf, "EXC desc=");
    p = dbgPutHex(buf, p, sizeof buf, err_desc);
    p = dbgPutStr(buf, p, sizeof buf, " pc=");
    p = dbgPutAddrMod(buf, p, sizeof buf, pc);
    p = dbgPutStr(buf, p, sizeof buf, " lr=");
    p = dbgPutAddrMod(buf, p, sizeof buf, lr);
    p = dbgPutStr(buf, p, sizeof buf, " esr=");
    p = dbgPutHex(buf, p, sizeof buf, esr);
    p = dbgPutStr(buf, p, sizeof buf, " far=");
    p = dbgPutHex(buf, p, sizeof buf, (u32)(far >> 32));
    p = dbgPutStr(buf, p, sizeof buf, ":");
    p = dbgPutHex(buf, p, sizeof buf, (u32)far);
    p = dbgPutStr(buf, p, sizeof buf, " sp=");
    p = dbgPutHex(buf, p, sizeof buf, (u32)sp_v);
    /* Walk up to 4 frames from fp */
    u64 cur_fp = fp & 0x0000FFFFFFFFFFFFull;
    for (u32 f = 0; f < 4 && cur_fp && !(cur_fp & 7); f++) {
        MemoryInfo fmi = {0};
        u32 fpg = 0;
        if (R_FAILED(svcQueryMemory(&fmi, &fpg, cur_fp)) || !(fmi.perm & Perm_R) || cur_fp + 16 > fmi.addr + fmi.size) break;
        const u64* pair = (const u64*)(uintptr_t)cur_fp;
        p = dbgPutStr(buf, p, sizeof buf, " f");
        p = dbgPutDec(buf, p, sizeof buf, f);
        p = dbgPutStr(buf, p, sizeof buf, "=");
        p = dbgPutAddrMod(buf, p, sizeof buf, pair[1]);
        cur_fp = pair[0] & 0x0000FFFFFFFFFFFFull;
    }
    if (p + 1 < sizeof buf) buf[p++] = '\n';
    dbgAppendRaw(buf, p);
}

static void dbgAbortObserver(const void* info_ptr) {
    if (!dbg_ready || !info_ptr) return;
    const u8* b = (const u8*)info_ptr;
    const u64 expr = rd64(b + 0x10);
    const u64 func = rd64(b + 0x18);
    const u64 file = rd64(b + 0x20);
    const u32 line = rd32(b + 0x28);
    const u32 res = rd32(b + 0x30);
    char buf[320];
    u32 p = 0;
    p = dbgPutStr(buf, p, sizeof buf, "ABORT res=");
    p = dbgPutHex(buf, p, sizeof buf, res);
    p = dbgPutStr(buf, p, sizeof buf, " (");
    p = dbgPutDec(buf, p, sizeof buf, 2000u + (res & 0x1FFu));
    p = dbgPutStr(buf, p, sizeof buf, "-");
    p = dbgPutDec(buf, p, sizeof buf, (res >> 9) & 0x1FFFu);
    p = dbgPutStr(buf, p, sizeof buf, ") line=");
    p = dbgPutDec(buf, p, sizeof buf, line);
    p = dbgPutStr(buf, p, sizeof buf, " fn=");
    p = dbgPutSafeStr(buf, p, sizeof buf, func, 48);
    p = dbgPutStr(buf, p, sizeof buf, " expr=");
    p = dbgPutSafeStr(buf, p, sizeof buf, expr, 64);
    p = dbgPutStr(buf, p, sizeof buf, " file=");
    p = dbgPutSafeStr(buf, p, sizeof buf, file, 48);
    if (p + 1 < sizeof buf) buf[p++] = '\n';
    dbgAppendRaw(buf, p);
}

static int dbgSdkUserExceptionHandler(void* info_ptr) {
    dbgUserExceptionHandler(info_ptr);
    return 0;
}

__attribute__((noinline)) static void dbgInstallHandlersOnce(void) {
    if (!dbg_ready || __atomic_exchange_n(&dbg_handlers_done, 1u, __ATOMIC_ACQ_REL)) return;
    int h_exc = 0, h_ab = 0, h_sab = 0;
    if (nnOsEnableUserExceptionHandlerOnDebugging) {
        nnOsEnableUserExceptionHandlerOnDebugging(1);
    }
    if (nnOsSetSdkUserExceptionHandler) {
        nnOsSetSdkUserExceptionHandler(dbgSdkUserExceptionHandler, dbg_exc_stack, sizeof dbg_exc_stack, dbg_exc_info);
        h_exc |= 2;
    }
    if (nnOsSetUserExceptionHandler) {
        nnOsSetUserExceptionHandler(dbgUserExceptionHandler, dbg_exc_stack, sizeof dbg_exc_stack, dbg_exc_info);
        h_exc |= 1;
    }
    if (nnDiagInitAbortObserverHolder && nnDiagRegisterAbortObserver) {
        nnDiagInitAbortObserverHolder(dbg_abort_holder, dbgAbortObserver);
        nnDiagRegisterAbortObserver(dbg_abort_holder);
        h_ab = 1;
    }
    if (nnDiagInitSdkAbortObserverHolder && nnDiagRegisterSdkAbortObserver) {
        nnDiagInitSdkAbortObserverHolder(dbg_sdk_abort_holder, dbgAbortObserver);
        nnDiagRegisterSdkAbortObserver(dbg_sdk_abort_holder);
        h_sab = 1;
    }
    char buf[64];
    u32 p = 0;
    p = dbgPutStr(buf, p, sizeof buf, "HANDLERS exc=");
    p = dbgPutDec(buf, p, sizeof buf, (u32)h_exc);
    p = dbgPutStr(buf, p, sizeof buf, " ab=");
    p = dbgPutDec(buf, p, sizeof buf, (u32)h_ab);
    p = dbgPutStr(buf, p, sizeof buf, " sab=");
    p = dbgPutDec(buf, p, sizeof buf, (u32)h_sab);
    if (p + 1 < sizeof buf) buf[p++] = '\n';
    dbgAppendRaw(buf, p);
}

__attribute__((noinline)) static void dbgLogSvcErr(const char* tag, u32 h, u32 cmd, u32 rc) {
    if (!dbg_ready) return;
    const u32 seq = __atomic_fetch_add(&dbg_err_count, 1, __ATOMIC_RELAXED);
    if (seq >= 64) return;
    char sname[9];
    dbgLookupHandleName(h, sname);
    char buf[112];
    u32 p = 0;
    p = dbgPutStr(buf, p, sizeof buf, tag);
    p = dbgPutStr(buf, p, sizeof buf, " #");
    p = dbgPutDec(buf, p, sizeof buf, seq);
    p = dbgPutStr(buf, p, sizeof buf, " ");
    if (sname[0]) p = dbgPutStr(buf, p, sizeof buf, sname);
    else p = dbgPutHex(buf, p, sizeof buf, h);
    p = dbgPutStr(buf, p, sizeof buf, " cmd=");
    p = dbgPutDec(buf, p, sizeof buf, cmd);
    p = dbgPutStr(buf, p, sizeof buf, " rc=");
    p = dbgPutHex(buf, p, sizeof buf, rc);
    if (p + 1 < sizeof buf) buf[p++] = '\n';
    dbgAppendRaw(buf, p);
}

__attribute__((noinline)) static void dbgLogHostErr(u32 h, u32 cmd, u32 rc) {
    if (!dbg_ready) return;
    const u32 seq = __atomic_fetch_add(&dbg_err_count, 1, __ATOMIC_RELAXED);
    if (seq >= 64) return;
    char sname[9];
    dbgLookupHandleName(h, sname);
    char buf[96];
    u32 p = 0;
    p = dbgPutStr(buf, p, sizeof buf, "HOST_ERR #");
    p = dbgPutDec(buf, p, sizeof buf, seq);
    p = dbgPutStr(buf, p, sizeof buf, " ");
    if (sname[0]) p = dbgPutStr(buf, p, sizeof buf, sname);
    else p = dbgPutHex(buf, p, sizeof buf, h);
    p = dbgPutStr(buf, p, sizeof buf, " cmd=");
    p = dbgPutDec(buf, p, sizeof buf, cmd);
    p = dbgPutStr(buf, p, sizeof buf, " rc=");
    p = dbgPutHex(buf, p, sizeof buf, rc);
    if (p + 1 < sizeof buf) buf[p++] = '\n';
    dbgAppendRaw(buf, p);
}

__attribute__((noinline)) static void dbgLogIpc(const char* svc, u32 cmd, int domain, int first, u32 result) {
    if (!dbg_ready) return;
    /* Deduplicate consecutive identical (svc, cmd) bursts (e.g. 100x BuildRandom) so later services stay visible */
    static char last_svc[9];
    static u32 last_cmd = ~0u;
    int dup = 0;
    dbgTake();
    if (cmd == last_cmd && same8(svc, last_svc)) {
        dup = 1;
    } else {
        for (u32 k = 0; k < 8; k++) last_svc[k] = svc[k];
        last_svc[8] = 0;
        last_cmd = cmd;
    }
    dbgGive();
    if (dup) return;
    const u32 seq = __atomic_fetch_add(&dbg_ipc_count, 1, __ATOMIC_RELAXED);
    if (seq >= 128) return;
    char buf[96];
    u32 p = 0;
    p = dbgPutStr(buf, p, sizeof buf, "IPC #");
    p = dbgPutDec(buf, p, sizeof buf, seq);
    p = dbgPutStr(buf, p, sizeof buf, " ");
    p = dbgPutStr(buf, p, sizeof buf, svc);
    p = dbgPutStr(buf, p, sizeof buf, " cmd=");
    p = dbgPutDec(buf, p, sizeof buf, cmd);
    p = dbgPutStr(buf, p, sizeof buf, domain ? (first ? " dom0" : " domC") : (first ? " plain0" : " plainC"));
    if (result) {
        p = dbgPutStr(buf, p, sizeof buf, " rc=");
        p = dbgPutHex(buf, p, sizeof buf, result);
    }
    if (p + 1 < sizeof buf) buf[p++] = '\n';
    dbgAppendRaw(buf, p);
}

/// The user's folder: its place in save_users, or -1. Made on the card; a
/// folder that can't be made isn't served (and is tried again when asked).
static int saveUser(u64 lo, u64 hi) {
    saveTake();
    int at = -1;
    for (u32 k = 0; k < save_user_count; k++)
        if (save_users[k].lo == lo && save_users[k].hi == hi) at = (int)k;
    if (at < 0 && save_user_count < SAVE_USERS) {
        at = (int)save_user_count++;
        char* p = save_users[at].prefix;
        u32 n = 0;
        for (; standinSaves.dir[n] && n < sizeof standinSaves.dir - 1; n++) p[n] = standinSaves.dir[n];
        p[n++] = '/';
        if (!lo && (hi & 0xFFu) == 2) {
            static const char s[] = "bcat";
            for (u32 i = 0; s[i]; i++) p[n++] = s[i];
        } else if (!lo && (hi & 0xFFu) == 3) {
            static const char s[] = "device";
            for (u32 i = 0; s[i]; i++) p[n++] = s[i];
        } else if (!lo && (hi & 0xFFu) == 4) {
            static const char s[] = "temp";
            for (u32 i = 0; s[i]; i++) p[n++] = s[i];
        } else if (!lo && (hi & 0xFFu) == 5) {
            static const char s[] = "cache";
            for (u32 i = 0; s[i]; i++) p[n++] = s[i];
            const u32 cidx = (u32)((hi >> 8) & 0xFFFFu);
            if (cidx) {
                p[n++] = '_';
                for (int sh = 12; sh >= 0; sh -= 4) p[n++] = "0123456789abcdef"[(cidx >> sh) & 15];
            }
        } else {
            for (int half = 0; half < 2; half++)
                for (int shift = 60; shift >= 0; shift -= 4) p[n++] = "0123456789abcdef"[((half ? lo : hi) >> shift) & 15];
        }
        p[n] = 0;
        save_users[at].lo = lo, save_users[at].hi = hi, save_users[at].ready = 0;
    }
    const int ready = at >= 0 && save_users[at].ready;
    saveGive();
    if (at < 0) return -1;
    if (!ready) {
        const Result rc = saveMkdir(save_users[at].prefix);
        if (R_FAILED(rc) && rc != 0x402) return -1;
        saveTake();
        save_users[at].ready = 1;
        saveGive();
    }
    return at;
}

static int saveSlotEx(u8 kind, u8 user, Handle real, u64 fsz) {
    saveTake();
    int at = -1;
    for (int k = 0; k < SAVE_SLOTS && at < 0; k++)
        if (save_slots[k].kind == SaveFree) at = k;
    if (at >= 0) save_slots[at].kind = kind, save_slots[at].user = user, save_slots[at].real = real, save_slots[at].file_size = fsz;
    saveGive();
    return at;
}
static int saveSlot(u8 kind, u8 user, Handle real) { return saveSlotEx(kind, user, real, 0); }

/// The data of a request: where it starts (16-aligned from the message).
static u8* saveData(u8* m, const HipcParsedRequest* req) {
    const u8* d = (const u8*)req->data.data_words;
    return m + (((u64)(d - m) + 15) & ~15ull);
}

/// The paths of a request to the save's file system (its pointer buffers),
/// given the user's folder before them. At most two (a rename's). 0 when one
/// doesn't fit or attempts sandbox escape ("..", backslash, or relative path).
static int savePaths(HipcParsedRequest* req, const char* prefix, char (*paths)[0x301]) {
    const u32 count = req->meta.num_send_statics < 2 ? req->meta.num_send_statics : 2;
    for (u32 k = 0; k < count; k++) {
        HipcStaticDescriptor* desc = &req->data.send_statics[k];
        const char* said = hipcGetStaticAddress(desc);
        const u64 size = hipcGetStaticSize(desc);
        if (!said || size == 0) return 0;
        u64 slen = 0;
        while (slen < size && said[slen]) slen++;
        if (slen > 0 && said[0] != '/') return 0;
        for (u64 j = 0; j < slen; j++) {
            if (said[j] == '\\') return 0;
            if (said[j] == '.' && j + 1 < slen && said[j + 1] == '.') {
                const int prev_ok = (j == 0 || said[j - 1] == '/');
                const int next_ok = (j + 2 == slen || said[j + 2] == '/');
                if (prev_ok && next_ok) return 0;
            }
        }
        char* p = paths[k];
        u32 n = 0;
        for (; prefix[n] && n < 0x300; n++) p[n] = prefix[n];
        // (the save's root, "/", is the user's folder itself)
        const int root = (slen == 1 && said[0] == '/');
        for (u64 j = 0; !root && j < slen; j++) {
            if (n >= 0x300) return 0;
            p[n++] = said[j];
        }
        for (u32 j = n; j < 0x301; j++) p[j] = 0;
        *desc = hipcMakeSendStatic(p, 0x301, (u8)desc->index);
    }
    return 1;
}

/// An answer with no domain: a result, and a session when there is one.
static void saveAnswerPlain(u8* m, u32 result, u32 session) {
    zero(m, 0x100);
    if (session) {
        put32(m + 4, 0x80000000u | 8), put32(m + 8, 1u << 5), put32(m + 12, session);
    } else {
        put32(m + 4, 6);
    }
    put32(m + 16, SFCO), put32(m + 24, result);
}
/// An answer in a domain: a result, what it carries, and an object's number
/// when there is one (right after the answer's header).
static void saveAnswerDomain(u8* m, u32 result, const u8* raw, u32 raw_size, u32 object) {
    zero(m, 0x100);
    if (raw_size > 0xD0) raw_size = 0xD0;
    put32(m + 16, object ? 1 : 0);
    put32(m + 32, SFCO), put32(m + 40, result);
    for (u32 k = 0; k < raw_size && !object; k++) m[48 + k] = raw[k];
    if (object) put32(m + 48, object);
    put32(m + 4, (8 + 16 + 16 + (object ? 4 : raw_size) + 3) / 4);
}

/// Whether what follows a request's header opens an account, device, temporary,
/// or cache save of the game itself.
static int saveAsked(const u8* raw, u64* lo, u64* hi) {
    const u8* attr = raw + 8;
    const u64 program = rd64(attr);
    const u8 space = raw[0];
    const u8 stype = attr[0x20];
    if (program) {
        const u64 t0 = standinSaves.title;
        const u64 t1 = standinHost.host_tid;
        const u64 t2 = standinHost.target_tid;
        if ((t0 || t1 || t2) && program != t0 && program != t1 && program != t2) return 0;
    }
    if (space == 1 && stype == 1 && !attr[0x21] && !attr[0x22] && !attr[0x23]) {
        *lo = rd64(attr + 8), *hi = rd64(attr + 16);
        return (*lo | *hi) != 0;
    }
    if (space == 1 && stype == 2) {
        *lo = 0, *hi = 2;
        return 1;
    }
    if (space == 1 && stype == 3) {
        *lo = 0, *hi = 3;
        return 1;
    }
    if (space == 3 && stype == 4) {
        *lo = 0, *hi = 4;
        return 1;
    }
    if ((space == 1 || space == 4) && stype == 5) {
        const u32 idx = (u32)attr[0x22] | ((u32)attr[0x23] << 8);
        *lo = 0, *hi = 5u | ((u64)idx << 8);
        return 1;
    }
    return 0;
}

/// Opens a RomFS image file on the SD card for AOC / S2E storage emulation.
__attribute__((noinline)) static int aocOpenSdFile(const volatile char* vpath, Handle* out_h, u64* out_sz) {
    if (!aoc_sd_ok || !vpath || !vpath[0]) return 0;
    char p[0x301];
    u32 n = 0;
    for (; vpath[n] && n < 127; n++) p[n] = vpath[n];
    for (u32 k = n; k < sizeof p; k++) p[k] = 0;
    Service sd, f = {0};
    serviceCreate(&sd, save_sd);
    u32 mode = 1;  // FsOpenMode_Read
    Result rc = serviceDispatchIn(&sd, 8, mode,
        .buffer_attrs = {SfBufferAttr_HipcPointer | SfBufferAttr_In},
        .buffers = {{p, sizeof p}},
        .out_num_objects = 1,
        .out_objects = &f);
    if (R_FAILED(rc) || !f.session) return 0;
    s64 sz = 0;
    rc = serviceDispatchOut(&f, 4, sz);
    if (R_FAILED(rc) || sz <= 0) {
        serviceClose(&f);
        return 0;
    }
    *out_h = f.session;
    *out_sz = (u64)sz;
    return 1;
}

/// Handles IStorage commands (Read=0, GetSize=4) on an SD-backed AOC/S2E image.
__attribute__((noinline)) static u32 aocStorageHandle(u8* m, u64 size, int user_buffer, HipcParsedRequest* req, u8* d, Handle real, u64 file_size, int domain) {
    const u64 limit = user_buffer ? size : 0x100;
    const u8* q = domain ? d + 16 : d;
    if (q + 16 > m + limit || rd32(q) != SFCI) {
        if (domain) saveAnswerDomain(m, SAVE_NONE, 0, 0, 0);
        else saveAnswerPlain(m, SAVE_NONE, 0);
        return 0;
    }
    const u32 cmd = rd32(q + 8);
    if (cmd == 4) {  // IStorage::GetSize
        u8 out8[8];
        const u64 sz = file_size;
        put32(out8, (u32)sz);
        put32(out8 + 4, (u32)(sz >> 32));
        if (domain) saveAnswerDomain(m, 0, out8, 8, 0);
        else {
            zero(m, 0x100);
            put32(m + 4, 8), put32(m + 16, SFCO), put32(m + 24, 0);
            put32(m + 32, (u32)sz), put32(m + 36, (u32)(sz >> 32));
        }
        return 0;
    }
    if (cmd == 0) {  // IStorage::Read(u64 offset, u64 read_size)
        if (q + 32 > m + limit || req->meta.num_recv_buffers < 1) {
            if (domain) saveAnswerDomain(m, 0x2EE202u, 0, 0, 0);
            else saveAnswerPlain(m, 0x2EE202u, 0);
            return 0;
        }
        const u64 off = rd64(q + 16);
        const u64 rsz = rd64(q + 24);
        void* rbuf = (void*)hipcGetBufferAddress(&req->data.recv_buffers[0]);
        const u64 rcap = hipcGetBufferSize(&req->data.recv_buffers[0]);
        u32 rc = 0;
        if (rsz > rcap || off > file_size || rsz > file_size - off) {
            rc = 0x2EE202u;
        } else if (rsz > 0) {
            struct { u32 opt; u32 pad; u64 off; u64 sz; } in = {0, 0, off, rsz};
            u64 got = 0;
            Service f;
            serviceCreate(&f, real);
            rc = serviceDispatchInOut(&f, 0, in, got,
                .buffer_attrs = {SfBufferAttr_HipcMapAlias | SfBufferAttr_Out | SfBufferAttr_HipcMapTransferAllowsNonSecure},
                .buffers = {{rbuf, rsz}});
            if (!rc && got != rsz) rc = 0x2EE202u;
        }
        if (domain) saveAnswerDomain(m, rc, 0, 0, 0);
        else saveAnswerPlain(m, rc, 0);
        return 0;
    }
    if (domain) saveAnswerDomain(m, 0, 0, 0, 0);
    else saveAnswerPlain(m, 0, 0);
    return 0;
}

/// Answers aoc:u requests from standinAoc so Host DLC never leaks and extracted
/// Switch 2 Edition Upgrade Packs / DLCs appear installed to the game.
__attribute__((noinline)) static int aocTry(u8* m, u64 size, u32 h, int user_buffer, u32* out) {
    if (!standinAoc.active) return 0;
    const int synth = (h == AOC_SYNTH_HANDLE);
    if (!synth && !aocTrackHas(h)) return 0;
    const u32 type = rd32(m) & 0xFFFF;
    if (type != 4 && type != 6) {
        if (!synth) return 0;
        zero(m, 0x100);
        put32(m + 4, 6), put32(m + 16, SFCO);
        *out = 0;
        return 1;
    }
    HipcParsedRequest req = hipcParseRequest(m);
    u8* d = saveData(m, &req);
    const u64 limit = user_buffer ? size : 0x100;
    const u8* end = (const u8*)req.data.data_words + 4 * req.meta.num_data_words;
    if (end > m + limit || d + 16 > end) return 0;
    const int domain = (rd32(d) != SFCI && d + 32 <= end && rd32(d + 16) == SFCI);
    const u8* q = domain ? d + 16 : d;
    if (rd32(q) != SFCI || (domain && d[0] != 1)) return 0;
    const u32 cmd = rd32(q + 8);
    const u32 count = standinAoc.count <= AOC_MAX ? standinAoc.count : AOC_MAX;
    u8 raw[8] = {0};
    u32 raw_size = 0;
    if (cmd == 2) {  // CountAddOnContent
        put32(raw, count), raw_size = 4;
    } else if (cmd == 3) {  // ListAddOnContent(u32 offset, u32 count)
        const u32 from = q + 24 <= end ? rd32(q + 16) : 0;
        const u32 want = q + 24 <= end ? rd32(q + 20) : 0;
        u8* dst = 0;
        u64 dst_sz = 0;
        if (req.meta.num_recv_buffers > 0) {
            dst = (u8*)hipcGetBufferAddress(&req.data.recv_buffers[0]);
            dst_sz = hipcGetBufferSize(&req.data.recv_buffers[0]);
        }
        if ((!dst || !dst_sz) && req.meta.num_recv_statics > 0 && req.data.recv_list) {
            dst = (u8*)(uintptr_t)((u64)req.data.recv_list[0].address_low | ((u64)req.data.recv_list[0].address_high << 32));
            dst_sz = req.data.recv_list[0].size;
        }
        u32 n = 0;
        for (u32 k = from; k < count && n < want && dst && (u64)(n + 1) * 4 <= dst_sz; k++, n++)
            put32(dst + n * 4, standinAoc.entries[k].index);
        put32(raw, n), raw_size = 4;
    } else if (cmd == 6 || cmd == 7 || cmd == 11 || cmd == 12 || cmd == 50) {
        raw_size = 0;
    } else if (synth && cmd == 8) {
        /* GetAddOnContentListChangedEvent: return a valid non-signaled copy handle */
        zero(m, 0x100);
        put32(m + 4, 0x80000000u | 8);
        put32(m + 8, 1u << 1);  // 1 copy handle
        put32(m + 12, AOC_EVENT_HANDLE);
        put32(m + 16, SFCO);
        *out = 0;
        return 1;
    } else if (!synth) {
        return 0;  // let real aoc:u answer events / other queries
    }
    if (domain) {
        saveAnswerDomain(m, 0, raw, raw_size, 0);
    } else {
        zero(m, 0x100);
        put32(m + 4, (16 + 16 + raw_size + 3) / 4);
        put32(m + 16, SFCO);
        for (u32 k = 0; k < raw_size; k++) m[32 + k] = raw[k];
    }
    *out = 0;
    return 1;
}

/// Issues IApplicationFunctions::NotifyRunning (cmd 40) once when running on a
/// Manual-Logo Host (logo_handling == 1) so the game never hangs behind the startup logo.
__attribute__((noinline)) static void appAutoNotifyRunning(u32 app_fn_h) {
    if (!(standinHost.flags & HST_FLAG_AUTO_LOGO)) return;
    if (__atomic_test_and_set(&auto_logo_sent, __ATOMIC_ACQ_REL)) return;
    u8* t = tls();
    u8 saved_tls[0x100];
    for (u32 k = 0; k < 0x100; k++) saved_tls[k] = t[k];
    zero(t, 0x100);
    put32(t, 4);
    put32(t + 4, 8);
    put32(t + 16, SFCI);
    put32(t + 24, 40);  // NotifyRunning
    svcSendSyncRequest(app_fn_h);
    for (u32 k = 0; k < 0x100; k++) t[k] = saved_tls[k];
}

static void hstWriteAccountParam(HipcParsedRequest* req, u64 off) {
    u8* dst = 0;
    u64 dst_sz = 0;
    if (req->meta.num_recv_buffers > 0) {
        dst = (u8*)hipcGetBufferAddress(&req->data.recv_buffers[0]);
        dst_sz = hipcGetBufferSize(&req->data.recv_buffers[0]);
    }
    if ((!dst || !dst_sz) && req->meta.num_recv_statics > 0 && req->data.recv_list) {
        dst = (u8*)(uintptr_t)((u64)req->data.recv_list[0].address_low |
                               ((u64)req->data.recv_list[0].address_high << 32));
        dst_sz = req->data.recv_list[0].size;
    }
    u8 param[0x88];
    zero(param, sizeof param);
    put32(param + 0x00, 0xC79497CAu);  // AccountLaunchParameter magic
    put32(param + 0x04, 1u);           // is_account_selected = 1
    put32(param + 0x08, (u32)(standinHost.uid_lo & 0xFFFFFFFFull));
    put32(param + 0x0C, (u32)(standinHost.uid_lo >> 32));
    put32(param + 0x10, (u32)(standinHost.uid_hi & 0xFFFFFFFFull));
    put32(param + 0x14, (u32)(standinHost.uid_hi >> 32));
    if (dst && off < sizeof param) {
        u64 avail = sizeof param - off;
        if (dst_sz > avail) dst_sz = avail;
        for (u64 k = 0; k < dst_sz; k++) dst[k] = param[off + k];
    }
    if (standinDebug.debug_log) dbgLogSm("SYNTH_UID", "IStorage", dst && dst_sz ? "ReadOK" : "ReadNULL");
}

static void hstHandleControl(u8* m, u32 h) {
    const u8* q = payload(m, "SFCI");
    const u32 cmd = q ? rd32(q + 8) : ~0u;
    if (cmd == 2) {  // CloneCurrentObject
        saveAnswerPlain(m, 0, h);
        return;
    }
    zero(m, 0x100);
    put32(m + 4, 10);
    put32(m + 16, SFCO);
    if (cmd == 3) put32(m + 32, 0x1000u);      // QueryPointerBufferSize -> 4096 B
    else if (cmd == 0) put32(m + 32, 0x100u);  // ConvertCurrentObjectToDomain
}

/// Intercepts appletOE IApplicationFunctions (verified HOS cmd IDs 1, 20, 21, 25,
/// 26, 27, 28, 40, 65-67) and synthetic PreselectedUser IStorage / IStorageAccessor
/// handles (both Plain and Domain sessions!) so weak Hosts boot cleanly.
__attribute__((noinline)) static int appFnTry(u8* m, u64 size, u32 h, int user_buffer, u32* out) {
    const u32 type = rd32(m) & 0xFFFF;
    if (h == HST_STORAGE_HANDLE) {
        if (type == 2 || type == 15) { *out = 0xF601u; return 1; }
        if (type == 5 || type == 7) { hstHandleControl(m, h); *out = 0; return 1; }
        if (type != 4 && type != 6) return 0;
        const u8* q = payload(m, "SFCI");
        const u32 cmd = q ? rd32(q + 8) : ~0u;
        if (cmd == 0) saveAnswerPlain(m, 0, HST_ACCESSOR_HANDLE);
        else saveAnswerPlain(m, 0, 0);
        *out = 0;
        return 1;
    }
    if (h == HST_ACCESSOR_HANDLE) {
        if (type == 2 || type == 15) { *out = 0xF601u; return 1; }
        if (type == 5 || type == 7) { hstHandleControl(m, h); *out = 0; return 1; }
        if (type != 4 && type != 6) return 0;
        HipcParsedRequest req = hipcParseRequest(m);
        u8* d = saveData(m, &req);
        const u64 limit = user_buffer ? size : 0x100;
        const u8* end = (const u8*)req.data.data_words + 4 * req.meta.num_data_words;
        if (end > m + limit || d + 16 > end || rd32(d) != SFCI) return 0;
        const u32 cmd = rd32(d + 8);
        if (cmd == 0) {  // IStorageAccessor::GetSize -> s64 0x88
            zero(m, 0x100);
            put32(m + 4, 10);
            put32(m + 16, SFCO);
            put32(m + 32, 0x88u);
            put32(m + 36, 0);
            *out = 0;
            return 1;
        }
        if (cmd == 11 && d + 24 <= end) {  // IStorageAccessor::Read(s64 offset)
            hstWriteAccountParam(&req, rd64(d + 16));
            saveAnswerPlain(m, 0, 0);
            *out = 0;
            return 1;
        }
        saveAnswerPlain(m, 0, 0);
        *out = 0;
        return 1;
    }

    if (!standinHost.active || (type != 4 && type != 6)) return 0;
    if (!htrackHas(app_fn_handles, 8, &app_fn_count, h)) return 0;

    HipcParsedRequest req = hipcParseRequest(m);
    u8* d = saveData(m, &req);
    const u64 limit = user_buffer ? size : 0x100;
    const u8* end = (const u8*)req.data.data_words + 4 * req.meta.num_data_words;
    if (end > m + limit || d + 16 > end) return 0;

    /* Domain session sub-object dispatch for synthetic HST_STORAGE_HANDLE / HST_ACCESSOR_HANDLE */
    if (rd32(d) != SFCI && d + 16 <= end) {
        const u8 dom_cmd = d[0];
        const u32 dom_obj = rd32(d + 4);
        if (dom_obj == HST_STORAGE_HANDLE || dom_obj == HST_ACCESSOR_HANDLE) {
            if (dom_cmd == 2) {  // Domain Close
                saveAnswerDomain(m, 0, 0, 0, 0);
                *out = 0;
                return 1;
            }
            if (dom_cmd == 1 && d + 32 <= end && rd32(d + 16) == SFCI) {
                const u32 cmd = rd32(d + 24);
                if (dom_obj == HST_STORAGE_HANDLE) {
                    if (cmd == 0) saveAnswerDomain(m, 0, 0, 0, HST_ACCESSOR_HANDLE);
                    else saveAnswerDomain(m, 0, 0, 0, 0);
                    *out = 0;
                    return 1;
                }
                if (dom_obj == HST_ACCESSOR_HANDLE) {
                    if (cmd == 0) {
                        u8 sz8[8] = {0x88, 0, 0, 0, 0, 0, 0, 0};
                        saveAnswerDomain(m, 0, sz8, 8, 0);
                        *out = 0;
                        return 1;
                    }
                    if (cmd == 11 && d + 40 <= end) {
                        hstWriteAccountParam(&req, rd64(d + 32));
                        saveAnswerDomain(m, 0, 0, 0, 0);
                        *out = 0;
                        return 1;
                    }
                    saveAnswerDomain(m, 0, 0, 0, 0);
                    *out = 0;
                    return 1;
                }
            }
        }
        return 0;
    }

    if (rd32(d) != SFCI) return 0;
    const u32 cmd = rd32(d + 8);

    if (cmd == 40) {
        __atomic_store_n(&auto_logo_sent, 1, __ATOMIC_RELEASE);
        return 0;
    }
    if ((standinHost.flags & HST_FLAG_AUTO_LOGO) && !__atomic_load_n(&auto_logo_sent, __ATOMIC_RELAXED)) {
        appAutoNotifyRunning(h);
    }

    /* cmd 1: PopLaunchParameter(u32 kind) — synthesize PreselectedUser (kind==2) if Host returns empty */
    if (cmd == 1 && (standinHost.flags & HST_FLAG_HAS_UID) && d + 20 <= end && rd32(d + 16) == 2u) {
        const u32 rc = user_buffer ? svcSendSyncRequestWithUserBuffer(m, size, h) : svcSendSyncRequest(h);
        if (rc == 0) {
            const u8* ans = payload(m, "SFCO");
            const u32 said = ans ? rd32(ans + 8) : 1u;
            if (said != 0) {
                if (standinDebug.debug_log) dbgLogSm("SYNTH_UID", "appletOE", "PopLaunchParam");
                saveAnswerPlain(m, 0, HST_STORAGE_HANDLE);
            }
        }
        *out = rc;
        return 1;
    }

    /* cmd 20: EnsureSaveData -> return 0 (required_size = 0) when SD Direct Saves is active */
    if (cmd == 20 && save_state == 1) {
        zero(m, 0x100);
        put32(m + 4, 10);
        put32(m + 16, SFCO);
        *out = 0;
        return 1;
    }

    /* cmd 21: GetDesiredLanguage -> return real system language code on single-lang/JP Hosts */
    if (cmd == 21 && (standinHost.flags & HST_FLAG_SPOOF_LANG) && standinHost.desired_lang_code) {
        zero(m, 0x100);
        put32(m + 4, 10);
        put32(m + 16, SFCO);
        put32(m + 32, (u32)(standinHost.desired_lang_code & 0xFFFFFFFFull));
        put32(m + 36, (u32)(standinHost.desired_lang_code >> 32));
        *out = 0;
        return 1;
    }

    /* cmd 25: ExtendSaveData -> return 0 when SD Direct Saves is active */
    if (cmd == 25 && save_state == 1) {
        saveAnswerPlain(m, 0, 0);
        *out = 0;
        return 1;
    }

    /* cmd 26 (GetSaveDataSize) & cmd 28 (GetSaveDataSizeMax) -> virtual quota when SD Direct Saves is active */
    if ((cmd == 26 || cmd == 28) && save_state == 1) {
        const u64 sm = (u64)(standinHost.virtual_save_mb ? standinHost.virtual_save_mb : 64u) << 20;
        const u64 jm = 4ull << 20;
        zero(m, 0x100);
        put32(m + 4, 12);
        put32(m + 16, SFCO);
        put32(m + 32, (u32)(sm & 0xFFFFFFFFull));
        put32(m + 36, (u32)(sm >> 32));
        put32(m + 40, (u32)(jm & 0xFFFFFFFFull));
        put32(m + 44, (u32)(jm >> 32));
        *out = 0;
        return 1;
    }

    /* cmd 27: CreateCacheStorage -> pre-create SD cache dir and return success */
    if (cmd == 27 && save_state == 1) {
        const u32 cidx = (d + 20 <= end) ? (rd32(d + 16) & 0xFFFFu) : 0u;
        saveUser(0, 5u | ((u64)cidx << 8));
        zero(m, 0x100);
        put32(m + 4, 12);
        put32(m + 16, SFCO);
        put32(m + 32, 1u);  // target = SdCard / valid
        *out = 0;
        return 1;
    }

    /* cmd 65/66/67: GamePlayRecording on VideoCaptureMode==0 Hosts */
    if ((cmd == 65 || cmd == 66 || cmd == 67) && (standinHost.flags & HST_FLAG_NO_VIDCAP)) {
        const u32 rc = user_buffer ? svcSendSyncRequestWithUserBuffer(m, size, h) : svcSendSyncRequest(h);
        if (rc == 0) {
            const u8* ans = payload(m, "SFCO");
            const u32 said = ans ? rd32(ans + 8) : 0;
            if (said != 0) {
                zero(m, 0x100);
                put32(m + 4, 10);
                put32(m + 16, SFCO);
            }
        }
        *out = rc;
        return 1;
    }

    return 0;
}

static u32 saveSend(u8* m, u64 size, Handle to, int user_buffer) {
    return user_buffer ? svcSendSyncRequestWithUserBuffer(m, size, to) : svcSendSyncRequest(to);
}

/// A request to one of the module's objects in the game's fsp-srv domain,
/// sent to the card's own object without the domain's header, and its answer
/// made a domain's again.
__attribute__((noinline)) static u32 saveDomain(u8* m, u64 size, int user_buffer, HipcParsedRequest* req, u8* d, u32 object) {
    const u32 at = object & 0xFFFF;
    if (at >= SAVE_SLOTS) {
        saveAnswerDomain(m, SAVE_NONE, 0, 0, 0);
        return 0;
    }
    saveTake();
    const u8 kind = save_slots[at].kind;
    const u8 user = save_slots[at].user;
    const Handle slot_real = save_slots[at].real;
    const u64 file_size = save_slots[at].file_size;
    saveGive();
    if (kind == SaveFree) {
        saveAnswerDomain(m, SAVE_NONE, 0, 0, 0);
        return 0;
    }
    if (kind == SaveAocStorage) {
        return aocStorageHandle(m, size, user_buffer, req, d, slot_real, file_size, 1);
    }
    char paths[2][0x301];
    const int fs = (kind == SaveFs);
    const Handle real = fs ? save_sd : slot_real;
    const u32 fs_cmd = (fs && rd32(d + 16) == SFCI) ? rd32(d + 24) : ~0u;
    // the domain's 16 bytes out: what follows them moved down, four words fewer
    u32 lists = req->meta.num_recv_statics;
    if (lists == HIPC_AUTO_RECV_STATIC) lists = 1;
    u8* end = (u8*)req->data.data_words + 4 * req->meta.num_data_words + 8 * lists;
    const u64 limit = user_buffer ? size : 0x100;
    if (end > m + limit || d + 32 > end || req->meta.num_data_words < 8 ||
        (fs && !savePaths(req, save_users[user % SAVE_USERS].prefix, paths))) {
        saveAnswerDomain(m, SAVE_NONE, 0, 0, 0);
        return 0;
    }
    const u32 token = rd32(d + 12);  // (a request with a context: its token goes with it)
    for (u8* p = d; p + 16 < end; p++) p[0] = p[16];
    put32(d + 12, token);
    u32 w1 = rd32(m + 4);
    const u32 list_at = w1 >> 20 & 0x7FF;  // (where the receive list is, in words, when the SDK says so)
    w1 = (w1 & ~0x3FFu) | ((req->meta.num_data_words - 4) & 0x3FF);
    if (list_at >= 4) w1 = (w1 & ~(0x7FFu << 20)) | (list_at - 4) << 20;
    put32(m + 4, w1);
    const u32 rc = saveSend(m, size, real, user_buffer);
    if (rc) return rc;
    const HipcResponse answer = hipcParseResponse(m);
    const u8* words = (const u8*)answer.data_words;
    const u8* s = m + (((u64)(words - m) + 15) & ~15ull);
    u8 raw[0xD0];
    u32 result = SAVE_NONE, made = 0, raw_size = 0;
    if (s + 16 <= m + limit && rd32(s) == SFCO) {
        result = rd32(s + 8);
        const s64 had = (s64)answer.num_data_words * 4 - (s64)(s - words) - 16;
        raw_size = had < 0 ? 0 : had > (s64)sizeof raw ? (u32)sizeof raw : (u32)had;
        if (s + 16 + raw_size > m + limit) raw_size = 0;
        for (u32 k = 0; k < raw_size; k++) raw[k] = s[16 + k];
    }
    if (fs) {
        /* Clamp GetFreeSpaceSize (11) / GetTotalSpaceSize (12) to 256 MiB to avoid 32-bit overflow on large SD cards */
        if (!result && (fs_cmd == 11 || fs_cmd == 12) && raw_size >= 8) {
            const u64 sp = rd64(raw);
            if (sp > 0x10000000ull) {
                put32(raw, 0x10000000u);
                put32(raw + 4, 0);
            }
        }
        /* Suppress UnsupportedOperation only on transactional save cmds (>= 16); never alter cmd 13/14! */
        if (result && fs_cmd >= 16 && fs_cmd != ~0u && (result & 0x1FFu) == 2u && ((result >> 9) & 0x1FFFu) >= 6000u) {
            result = 0;
        }
    }
    if (answer.num_move_handles) {
        const Handle given = answer.move_handles[0];
        const int slot = result ? -1 : saveSlot(SaveObject, 0, given);
        if (slot < 0) {
            svcCloseHandle(given);
            if (!result) result = SAVE_NONE;
        } else {
            __atomic_fetch_add(&save_domain_active, 1, __ATOMIC_RELEASE);
            made = 0x4E580000u | (u32)slot;
        }
    }
    saveAnswerDomain(m, result, raw, raw_size, made);
    return 0;
}

/// A request to the save's file system as a session of its own: its paths
/// given the user's folder, and sent to the card's file system as it is.
/// The session's own commands are answered here, since the card's file system
/// is one session shared by every user's save: a copy of the session is
/// another of the module's (the same user), how large a buffer it takes is
/// the card's to say, and it is never made a domain.
/// (Apart, as saveDomain is, so that the room for the paths is taken from the
/// stack only when a save is really asked of.)
__attribute__((noinline)) static u32 saveSession(u8* m, u64 size, int user_buffer, u8 user) {
    HipcParsedRequest req = hipcParseRequest(m);
    const u32 type = req.meta.type;
    if (type == 5 || type == 7) {
        const u8* d = saveData(m, &req);
        const u32 cmd = d + 16 <= m + (user_buffer ? size : 0x100) && rd32(d) == SFCI ? rd32(d + 8) : ~0u;
        if (cmd == 3) return saveSend(m, size, save_sd, user_buffer);
        if (cmd == 2 || cmd == 4) {
            const int slot = saveSlot(SaveFs, user, 0);
            if (slot < 0) saveAnswerPlain(m, SAVE_NONE, 0);
            else saveAnswerPlain(m, 0, 0x50000000u | (u32)slot);
            return 0;
        }
        saveAnswerPlain(m, SAVE_NONE, 0);
        return 0;
    }
    const u8* dreq = saveData(m, &req);
    const u64 limit = user_buffer ? size : 0x100;
    const u32 fs_cmd = (dreq + 16 <= m + limit && rd32(dreq) == SFCI) ? rd32(dreq + 8) : ~0u;
    char paths[2][0x301];
    if (!savePaths(&req, save_users[user % SAVE_USERS].prefix, paths)) {
        saveAnswerPlain(m, SAVE_NONE, 0);
        return 0;
    }
    const u32 rc = saveSend(m, size, save_sd, user_buffer);
    if (!rc && (fs_cmd == 11 || fs_cmd == 12 || (fs_cmd >= 16 && fs_cmd != ~0u))) {
        const HipcResponse ans = hipcParseResponse(m);
        u8* words = (u8*)ans.data_words;
        u8* s = m + (((u64)(words - m) + 15) & ~15ull);
        if (s + 16 <= m + limit && rd32(s) == SFCO) {
            const u32 res = rd32(s + 8);
            if (!res && (fs_cmd == 11 || fs_cmd == 12) && s + 24 <= m + limit) {
                if (rd64(s + 16) > 0x10000000ull) {
                    put32(s + 16, 0x10000000u);
                    put32(s + 20, 0);
                }
            } else if (res && fs_cmd >= 16 && (res & 0x1FFu) == 2u && ((res >> 9) & 0x1FFFu) >= 6000u) {
                put32(s + 8, 0);
            }
        }
    }
    return rc;
}

/// A request the SDK sends, looked at for the saves. 1: answered here (*out is
/// what the system call returns); 0: not the module's.
__attribute__((noinline)) static int savesTry(u8* m, u64 size, u32 h, int user_buffer, u32* out) {
    if (!save_state && !aoc_sd_ok) return 0;
    const u32 type = rd32(m) & 0xFFFF;
    if (SAVE_HANDLE(h)) {  // the save's file system or AOC storage, as a session of its own
        const u32 at = h & 0xFFFF;
        if (type == 2 || at >= SAVE_SLOTS) {
            *out = 0xF601;
            return 1;
        }
        saveTake();
        const u8 kind = save_slots[at].kind;
        const u8 user = save_slots[at].user;
        const Handle slot_real = save_slots[at].real;
        const u64 file_size = save_slots[at].file_size;
        saveGive();
        if (kind == SaveAocStorage) {
            HipcParsedRequest sreq = hipcParseRequest(m);
            u8* sd = saveData(m, &sreq);
            *out = aocStorageHandle(m, size, user_buffer, &sreq, sd, slot_real, file_size, 0);
            return 1;
        }
        if (kind != SaveFs) {
            *out = 0xF601;
            return 1;
        }
        *out = saveSession(m, size, user_buffer, user);
        return 1;
    }
    if (type != 4 && type != 6) return 0;
    HipcParsedRequest req = hipcParseRequest(m);
    u8* d = saveData(m, &req);
    const u8* end = (const u8*)req.data.data_words + 4 * req.meta.num_data_words;
    if (end > m + (user_buffer ? size : 0x100) || d + 16 > end) return 0;
    // (a request to open a save brings nothing but its numbers: no buffer, no handle, no process id)
    const int bare = !(rd32(m) >> 16) && !(rd32(m + 4) >> 31);
    u64 lo, hi;
    if (rd32(d) == SFCI) {  // no domain
        const u32 cmd = rd32(d + 8);
        if (aoc_sd_ok && cmd == 202 && standinAoc.count > 0 && bare && d + 32 <= end) {
            const u64 data_id = rd64(d + 24);
            if ((data_id >> 12) != 0x0100000000000ull && (data_id >> 12) != 0x0400000000000ull) {
                const u32 idx = (u32)(data_id & 0xFFFu);
                const u32 cnt = standinAoc.count <= AOC_MAX ? standinAoc.count : AOC_MAX;
                for (u32 k = 0; k < cnt; k++) {
                    if (standinAoc.entries[k].index == idx) {
                        Handle fh = INVALID_HANDLE;
                        u64 fsz = 0;
                        const int ok = aocOpenSdFile(standinAoc.entries[k].path, &fh, &fsz);
                        const int slot = ok ? saveSlotEx(SaveAocStorage, 0, fh, fsz) : -1;
                        if (slot < 0) { if (ok) svcCloseHandle(fh); saveAnswerPlain(m, SAVE_NONE, 0); }
                        else saveAnswerPlain(m, 0, 0x50000000u | (u32)slot);
                        *out = 0;
                        return 1;
                    }
                }
            }
        }
        if (aoc_sd_ok && (cmd == 205 || cmd == 212) && standinAoc.p0_romfs[0] && bare && d + 17 <= end) {
            const u8 pidx = d[16];
            if (pidx == 0 || pidx == 1) {
                Handle fh = INVALID_HANDLE;
                u64 fsz = 0;
                const int ok = aocOpenSdFile(standinAoc.p0_romfs, &fh, &fsz);
                const int slot = ok ? saveSlotEx(SaveAocStorage, 0, fh, fsz) : -1;
                if (slot < 0) { if (ok) svcCloseHandle(fh); saveAnswerPlain(m, SAVE_NONE, 0); }
                else saveAnswerPlain(m, 0, 0x50000000u | (u32)slot);
                *out = 0;
                return 1;
            }
        }
        if (!save_state) return 0;
        /* Save lifecycle virtualization on 0-MB / Demo Hosts (Create=22, Delete=25/28, Extend=32) */
        if (save_state == 1 && bare && (cmd == 22 || cmd == 25 || cmd == 28 || cmd == 32)) {
            if (cmd == 22 && d + 16 + 0x40 <= end) {
                /* CreateSaveDataFileSystem(SaveDataAttribute@+0, CreationInfo@+0x40, MetaInfo@+0x68) */
                u8 fake_req[0x48];
                fake_req[0] = 1;
                for (u32 k = 1; k < 8; k++) fake_req[k] = 0;
                for (u32 k = 0; k < 0x40; k++) fake_req[8 + k] = d[16 + k];
                if (saveAsked(fake_req, &lo, &hi)) {
                    saveUser(lo, hi);
                    saveAnswerPlain(m, 0, 0);
                    *out = 0;
                    return 1;
                }
            } else if ((cmd == 25 || cmd == 28 || cmd == 32) && (standinHost.flags & HST_FLAG_VIRT_NACP)) {
                saveAnswerPlain(m, 0, 0);
                *out = 0;
                return 1;
            }
        }
        if ((cmd != 51 && cmd != 53) || !bare || d + 16 + 0x48 > end || d + 16 + 0x48 + 16 < end || !saveAsked(d + 16, &lo, &hi)) return 0;
        const int user = save_state == 1 ? saveUser(lo, hi) : -1;
        const int slot = user < 0 ? -1 : saveSlot(SaveFs, (u8)user, 0);
        if (slot < 0) saveAnswerPlain(m, SAVE_NONE, 0);
        else saveAnswerPlain(m, 0, 0x50000000u | (u32)slot);
        *out = 0;
        return 1;
    }
    if (d[0] == 2 && SAVE_OBJECT(rd32(d + 4))) {  // an object of the module's closed
        const u32 at = rd32(d + 4) & 0xFFFF;
        if (at < SAVE_SLOTS) {
            saveTake();
            const u8 kind = save_slots[at].kind;
            const Handle real = save_slots[at].real;
            save_slots[at].kind = SaveFree;
            saveGive();
            if (kind != SaveFree) {
                u32 prev = __atomic_load_n(&save_domain_active, __ATOMIC_RELAXED);
                while (prev > 0 && !__atomic_compare_exchange_n(&save_domain_active, &prev, prev - 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {}
            }
            if (kind == SaveObject || kind == SaveAocStorage) svcCloseHandle(real);
        }
        zero(m, 0x100);
        *out = 0;
        return 1;
    }
    if (d[0] != 1 || d + 32 > end || rd32(d + 16) != SFCI) return 0;
    const u32 object = rd32(d + 4);
    if (SAVE_OBJECT(object)) {
        *out = saveDomain(m, size, user_buffer, &req, d, object);
        return 1;
    }
    const u32 cmd = rd32(d + 24);
    if (aoc_sd_ok && cmd == 202 && standinAoc.count > 0 && bare && !d[1] && d + 48 <= end) {
        const u64 data_id = rd64(d + 40);
        if ((data_id >> 12) != 0x0100000000000ull && (data_id >> 12) != 0x0400000000000ull) {
            const u32 idx = (u32)(data_id & 0xFFFu);
            const u32 cnt = standinAoc.count <= AOC_MAX ? standinAoc.count : AOC_MAX;
            for (u32 k = 0; k < cnt; k++) {
                if (standinAoc.entries[k].index == idx) {
                    Handle fh = INVALID_HANDLE;
                    u64 fsz = 0;
                    const int ok = aocOpenSdFile(standinAoc.entries[k].path, &fh, &fsz);
                    const int slot = ok ? saveSlotEx(SaveAocStorage, 0, fh, fsz) : -1;
                    if (slot < 0) { if (ok) svcCloseHandle(fh); saveAnswerDomain(m, SAVE_NONE, 0, 0, 0); }
                    else { __atomic_fetch_add(&save_domain_active, 1, __ATOMIC_RELEASE); saveAnswerDomain(m, 0, 0, 0, 0x4E580000u | (u32)slot); }
                    *out = 0;
                    return 1;
                }
            }
        }
    }
    if (aoc_sd_ok && (cmd == 205 || cmd == 212) && standinAoc.p0_romfs[0] && bare && !d[1] && d + 33 <= end) {
        const u8 pidx = d[32];
        if (pidx == 0 || pidx == 1) {
            Handle fh = INVALID_HANDLE;
            u64 fsz = 0;
            const int ok = aocOpenSdFile(standinAoc.p0_romfs, &fh, &fsz);
            const int slot = ok ? saveSlotEx(SaveAocStorage, 0, fh, fsz) : -1;
            if (slot < 0) { if (ok) svcCloseHandle(fh); saveAnswerDomain(m, SAVE_NONE, 0, 0, 0); }
            else { __atomic_fetch_add(&save_domain_active, 1, __ATOMIC_RELEASE); saveAnswerDomain(m, 0, 0, 0, 0x4E580000u | (u32)slot); }
            *out = 0;
            return 1;
        }
    }
    if (!save_state) return 0;
    if (save_state == 1 && bare && !d[1] && (cmd == 22 || cmd == 25 || cmd == 28 || cmd == 32)) {
        if (cmd == 22 && d + 32 + 0x40 <= end) {
            u8 fake_req[0x48];
            fake_req[0] = 1;
            for (u32 k = 1; k < 8; k++) fake_req[k] = 0;
            for (u32 k = 0; k < 0x40; k++) fake_req[8 + k] = d[32 + k];
            if (saveAsked(fake_req, &lo, &hi)) {
                saveUser(lo, hi);
                saveAnswerDomain(m, 0, 0, 0, 0);
                *out = 0;
                return 1;
            }
        } else if ((cmd == 25 || cmd == 28 || cmd == 32) && (standinHost.flags & HST_FLAG_VIRT_NACP)) {
            saveAnswerDomain(m, 0, 0, 0, 0);
            *out = 0;
            return 1;
        }
    }
    // (in a domain: no object brought, and the header's own count of what follows it: the request's 16 bytes and the 0x48)
    if ((cmd != 51 && cmd != 53) || !bare || d[1] || (d[2] | d[3] << 8) != 0x58 || d + 32 + 0x48 > end || !saveAsked(d + 32, &lo, &hi)) return 0;
    const int user = save_state == 1 ? saveUser(lo, hi) : -1;
    const int slot = user < 0 ? -1 : saveSlot(SaveFs, (u8)user, 0);
    if (slot < 0) saveAnswerDomain(m, SAVE_NONE, 0, 0, 0);
    else { __atomic_fetch_add(&save_domain_active, 1, __ATOMIC_RELEASE); saveAnswerDomain(m, 0, 0, 0, 0x4E580000u | (u32)slot); }
    *out = 0;
    return 1;
}

/// Picks the nearest set bit in a 64-bit capability mask (for deterministic thread clamping).
static s32 clampBitToMask(s32 want, u64 mask) {
    if (!mask) return want;
    if (want >= 0 && want < 64 && ((mask >> want) & 1ull)) return want;
    s32 best = -1, best_d = 1000;
    for (s32 b = 0; b < 64; b++) {
        if ((mask >> b) & 1ull) {
            s32 d = want >= b ? (want - b) : (b - want);
            if (d < best_d) { best_d = d; best = b; }
        }
    }
    return best >= 0 ? best : want;
}

/// O(1) offset of the 16-byte-aligned CMIF data section inside a HIPC message.
static inline u32 hipcDataOff(const u8* m) {
    const u32 w0 = rd32(m);
    const u32 w1 = rd32(m + 4);
    u32 off = 8;
    if (w1 >> 31) {
        const u32 sd = rd32(m + 8);
        off = 12 + ((sd & 1u) ? 8u : 0u) + 4u * (((sd >> 1) & 15u) + ((sd >> 5) & 15u));
    }
    off += 8u * ((w0 >> 16) & 15u) +
           12u * (((w0 >> 20) & 15u) + ((w0 >> 24) & 15u) + ((w0 >> 28) & 15u));
    return (off + 15u) & ~15u;
}

static inline int isFspInterceptCmd(u32 cmd) {
    return cmd == 51u || cmd == 53u || cmd == 22u || cmd == 25u || cmd == 28u ||
           cmd == 32u || cmd == 202u || cmd == 205u || cmd == 212u;
}

static u32 standinSendSync(u8* m, u64 size, u32 h, int user_buffer) {
    if (STOOD_HANDLE(h)) return standinAnswer(m, h);
    u32 saved = 0;
    if (HST_SYNTH_HANDLE(h)) {
        if (h == AOC_SYNTH_HANDLE) return aocTry(m, size, h, user_buffer, &saved) ? saved : 0xF601u;
        if (h == HST_STORAGE_HANDLE || h == HST_ACCESSOR_HANDLE)
            return appFnTry(m, size, h, user_buffer, &saved) ? saved : 0xF601u;
        return 0xE401u;
    }
    if (SAVE_HANDLE(h)) return savesTry(m, size, h, user_buffer, &saved) ? saved : 0xF601u;

    if (standinHost.active && htrackHas(app_fn_handles, 8, &app_fn_count, h)) {
        if (appFnTry(m, size, h, user_buffer, &saved)) return saved;
    }
    if (standinAoc.active && aocTrackHas(h)) {
        if (aocTry(m, size, h, user_buffer, &saved)) return saved;
    }

    const u32 w0 = rd32(m);
    const u32 type = w0 & 0xFFFFu;
    if (type == 4u || type == 6u) {
        const u64 limit = user_buffer ? size : 0x100u;
        const u32 raw = hipcDataOff(m);
        if (raw + 16u <= limit) {
            const u32 w_raw = rd32(m + raw);
            const int is_plain = (w_raw == SFCI);
            const int is_dom_hdr = !is_plain;
            const u32 dom_obj = is_dom_hdr ? rd32(m + raw + 4u) : 0u;
            const int is_dom_sfci = is_dom_hdr && (raw + 32u <= limit) && (rd32(m + raw + 16u) == SFCI);
            const u32 cmd = is_plain ? rd32(m + raw + 8u) : (is_dom_sfci ? rd32(m + raw + 24u) : ~0u);
            if (save_state || aoc_sd_ok) {
                const int dom_save_obj = is_dom_hdr &&
                    __atomic_load_n(&save_domain_active, __ATOMIC_RELAXED) && SAVE_OBJECT(dom_obj);
                const int bare_fsp = !(w0 >> 16) && !(rd32(m + 4u) >> 31) && isFspInterceptCmd(cmd);
                if ((dom_save_obj || bare_fsp) && savesTry(m, size, h, user_buffer, &saved)) {
                    return saved;
                }
            }
            if (standinDebug.debug_log ||
                cmd == 1u ||
                (standinHost.active &&
                 ((cmd == 0u && htrackHas(app_oe_handles, 4, &app_oe_count, h)) ||
                  (cmd == 20u && htrackHas(app_proxy_handles, 4, &app_proxy_count, h))))) {
                return sendReal(m, size, h, user_buffer);
            }
        } else if (standinDebug.debug_log) {
            return sendReal(m, size, h, user_buffer);
        }
        return user_buffer ? svcSendSyncRequestWithUserBuffer(m, size, h) : svcSendSyncRequest(h);
    }
    if (type == 17u || standinDebug.debug_log) {
        return sendReal(m, size, h, user_buffer);
    }
    return user_buffer ? svcSendSyncRequestWithUserBuffer(m, size, h) : svcSendSyncRequest(h);
}

/// A patched system call: r holds x0-x7 in, and x0-x7 out.
__attribute__((visibility("hidden"))) void standinSvc(u64* r, u32 n) {
#if defined(STANDIN_DIAG) && (STANDIN_DIAG == 2 || STANDIN_DIAG >= 4)
    // (a test build: the calls are patched, and every one goes to the kernel as it came)
    switch (n) {
    case 0x21: r[0] = svcSendSyncRequest((Handle)r[0]); return;
    case 0x22: r[0] = svcSendSyncRequestWithUserBuffer((void*)r[0], r[1], (Handle)r[2]); return;
    case 0x16: r[0] = svcCloseHandle((Handle)r[0]); return;
    case 0x12: r[0] = svcClearEvent((Handle)r[0]); return;
    case 0x17: r[0] = svcResetSignal((Handle)r[0]); return;
    case 0x18: {
        s32 index = -1;
        r[0] = svcWaitSynchronization(&index, (const Handle*)r[1], (s32)r[2], r[3]);
        r[1] = (u64)(s64)index;
        return;
    }
    }
    return;
#endif
    switch (n) {
    case 0x21: {
        r[0] = standinSendSync(tls(), 0x100u, (u32)r[0], 0);
        return;
    }
    case 0x22: {
        const u32 h = (u32)r[2];
        u8* m = (u8*)r[0];
        const u64 sz = r[1];
        if (!m || sz < 0x100u) {
            r[0] = (STOOD_HANDLE(h) || HST_SYNTH_HANDLE(h) || SAVE_HANDLE(h))
                       ? 0xE601u
                       : svcSendSyncRequestWithUserBuffer(m, sz, h);
            return;
        }
        r[0] = standinSendSync(m, sz, h, 1);
        return;
    }
    case 0x16: {
        const u32 h = (u32)r[0];
        if (HST_SYNTH_HANDLE(h)) { r[0] = 0; return; }
        aocTrackDel(h);
        htrackDel(app_oe_handles, 4, &app_oe_count, h);
        htrackDel(app_proxy_handles, 4, &app_proxy_count, h);
        htrackDel(app_fn_handles, 8, &app_fn_count, h);
        if (SAVE_HANDLE(h)) {  // the save's file system or AOC storage closed
            const u32 at = h & 0xFFFF;
            if (at < SAVE_SLOTS) {
                saveTake();
                const u8 kind = save_slots[at].kind;
                const Handle real = save_slots[at].real;
                if (kind == SaveFs || kind == SaveAocStorage) save_slots[at].kind = SaveFree;
                saveGive();
                if (kind == SaveAocStorage) svcCloseHandle(real);
            }
            r[0] = 0;
            return;
        }
        r[0] = STOOD_HANDLE(h) ? 0 : svcCloseHandle((Handle)h);
        return;
    }
    case 0x12:
        r[0] = (STOOD_HANDLE(r[0]) || HST_SYNTH_HANDLE(r[0])) ? 0 : svcClearEvent((Handle)r[0]);
        return;
    case 0x17:
        r[0] = (STOOD_HANDLE(r[0]) || HST_SYNTH_HANDLE(r[0])) ? 0 : svcResetSignal((Handle)r[0]);
        return;
    case 0x18: {  // in: x1 handles, w2 count, x3 timeout; out: w0 result, w1 index
        const u32* all = (const u32*)r[1];
        const s32 count = (s32)r[2];
        u32 real[64], place[64], used = 0, mine = 0;
        if (all && count > 0 && count <= 64) {
            for (s32 k = 0; k < count; k++) {
                if (STOOD_HANDLE(all[k]) || HST_SYNTH_HANDLE(all[k])) mine++;
                else real[used] = all[k], place[used++] = (u32)k;
            }
        }
        s32 index = -1;
        if (!mine) {
            r[0] = svcWaitSynchronization(&index, (const Handle*)all, count, r[3]);
            r[1] = (u64)(s64)index;
            return;
        }
        if (used == 0) {
            /* Never deadlock forever when waiting solely on stood-in handles with infinite timeout */
            if (r[3] == ~0ull) {
                svcSleepThread(16000000ull);
                r[0] = 0;
                r[1] = 0;
            } else {
                if (r[3] > 0) svcSleepThread(r[3]);
                r[0] = 0xEA01u;  // KernelError_TimedOut
                r[1] = (u64)(s64)-1;
            }
            return;
        }
        const u32 rc = svcWaitSynchronization(&index, (const Handle*)real, (s32)used, r[3]);
        r[0] = rc;
        r[1] = !rc && index >= 0 && (u32)index < used ? place[index] : (u64)(s64)index;
        return;
    }
    case 0x08: {  // svcCreateThread(out:x1 handle, in: x1 entry, x2 arg, x3 stack_top, w4 prio, w5 cpu_id)
        Handle th = INVALID_HANDLE;
        s32 prio = (s32)r[4];
        s32 cpu = (s32)r[5];
        u32 rc = svcCreateThread(&th, (ThreadFunc)(uintptr_t)r[1], (void*)(uintptr_t)r[2],
                                 (void*)(uintptr_t)r[3], prio, cpu);
        if (rc == 0xE001u || rc == 0xE201u) {
            if (allowed_prio_mask) prio = clampBitToMask(prio, allowed_prio_mask);
            if (cpu >= 0 && allowed_cpu_mask) cpu = clampBitToMask(cpu, allowed_cpu_mask);
            rc = svcCreateThread(&th, (ThreadFunc)(uintptr_t)r[1], (void*)(uintptr_t)r[2],
                                 (void*)(uintptr_t)r[3], prio, cpu);
            if (standinDebug.debug_log) dbgLogSvcErr("CLAMP_TH", (u32)prio, (u32)cpu, rc);
        }
        r[0] = rc;
        r[1] = th;
        return;
    }
    case 0x0D: {  // svcSetThreadPriority(w0 handle, w1 prio)
        s32 prio = (s32)r[1];
        u32 rc = svcSetThreadPriority((Handle)r[0], prio);
        if (rc == 0xE001u && allowed_prio_mask) {
            prio = clampBitToMask(prio, allowed_prio_mask);
            rc = svcSetThreadPriority((Handle)r[0], prio);
        }
        r[0] = rc;
        return;
    }
    case 0x0F: {  // svcSetThreadCoreMask(w0 handle, w1 ideal_core, x2 affinity_mask)
        s32 ideal = (s32)r[1];
        u64 mask = r[2];
        u32 rc = svcSetThreadCoreMask((Handle)r[0], ideal, mask);
        if (rc == 0xE201u && allowed_cpu_mask) {
            u64 clamped = mask & allowed_cpu_mask;
            if (!clamped) clamped = allowed_cpu_mask;
            if (ideal >= 0) ideal = clampBitToMask(ideal, clamped);
            rc = svcSetThreadCoreMask((Handle)r[0], ideal, clamped);
        }
        r[0] = rc;
        return;
    }
    case 0x26:
        if (standinDebug.debug_log) dbgLogBreak(r);
        svcBreak((u32)r[0], r[1], r[2]);
        return;
    case 0x07:
        if (standinDebug.debug_log) dbgLogExit(r);
        svcExitProcess();
        return;
    case 0x01: {
        void* out_addr = 0;
        const u32 rc = svcSetHeapSize(&out_addr, r[1]);
        if (rc && standinDebug.debug_log) dbgLogSvcErr("HEAP_ERR", 0, (u32)(r[1] >> 20), rc);
        r[0] = rc;
        r[1] = (u64)(uintptr_t)out_addr;
        return;
    }
    case 0x1F: {
        Handle ph = INVALID_HANDLE;
        const char* pname = (const char*)(uintptr_t)r[1];
        const u32 rc = svcConnectToNamedPort(&ph, pname);
        if (standinDebug.debug_log) {
            if (!rc && pname) dbgTrackHandle(ph, pname);
            if (rc || (pname && !same8(pname, "sm:"))) dbgLogPort(pname, rc);
        }
        r[0] = rc;
        r[1] = ph;
        return;
    }
    case 0x2C: {
        const u32 rc = svcMapPhysicalMemory((void*)(uintptr_t)r[0], r[1]);
        if (rc && standinDebug.debug_log) dbgLogSvcErr("MAP_ERR", (u32)(r[0] >> 20), (u32)(r[1] >> 20), rc);
        r[0] = rc;
        return;
    }
    case 0xFF:
        if (standinDebug.debug_log) dbgLogAbortBrk(r);
        __asm__ volatile("brk #0");
        return;
    }
}

// ---- installing -----------------------------------------------------------

static u32 svcWord(u32 n) { return 0xD4000001u | n << 5; }
static int branchFits(u64 from, u64 to) {
    const s64 offset = (s64)(to - from);
    return offset >= -0x8000000LL && offset < 0x8000000LL && !(offset & 3);
}
static u32 branch(u64 from, u64 to, int link) {
    return (link ? 0x94000000u : 0x14000000u) | ((u32)((s64)(to - from) >> 2) & 0x3FFFFFFu);
}

static Result openRo(Service* ro) {
    if (!nnSmInitialize || !nnSmFinalize || !nnSmGetServiceHandle)
        return MAKERESULT(Module_Libnx, LibnxError_NotFound);
    Result rc = nnSmInitialize();
    if (R_FAILED(rc)) return rc;
    static const char Name[] = "ldr:ro";
    Handle session = INVALID_HANDLE;
    rc = nnSmGetServiceHandle(&session, Name, sizeof(Name) - 1);
    nnSmFinalize();
    if (R_SUCCEEDED(rc)) serviceCreate(ro, session);
    return rc;
}

static struct {
    KaihenCodeWrite writes[MAX_SITES];
    u32 tramp_payload[2 * 4 * MAX_SITES];
    u32 site_payload[2 * MAX_SITES];
    u64 sites[MAX_SITES];
    u32 numbers[MAX_SITES];
} work;

static u32 inst_stage, inst_found, inst_rc_ro, inst_rc_attach, inst_rc_tramp, inst_rc_sites;
#ifdef STANDIN_DIAG
static u32 diag_found, diag_rc_ro = 0xFFFFFFFF, diag_rc_attach = 0xFFFFFFFF, diag_rc_tramp = 0xFFFFFFFF, diag_rc_sites = 0xFFFFFFFF;
static u64 diag_site, diag_tramp;
#endif
/// 1 when the SDK's calls were patched (both writes done); 0 when the game is left as it is.
static int install(void) {
    inst_stage = 1;
    // The SDK's code: the region that holds its SM client (supports both Perm_Rx and XOM Perm_X).
    MemoryInfo info = {0};
    u32 page = 0;
    if (!nnSmGetServiceHandle ||
        R_FAILED(svcQueryMemory(&info, &page, (u64)(uintptr_t)nnSmGetServiceHandle)) ||
        !(info.perm & Perm_X) || !info.size)
        return 0;
    inst_stage = 2;
    static const u32 numbers[] = {0x21, 0x22, 0x16, 0x12, 0x17, 0x18, 0x08, 0x0D, 0x0F,
                                  0x26, 0x07, 0x01, 0x1F, 0x2C, 0xFF};
    void (*const entries[])(void) = {standinEntry21, standinEntry22, standinEntry16,
                                     standinEntry12, standinEntry17, standinEntry18,
                                     standinEntry08, standinEntry0D, standinEntry0F,
                                     standinEntry26, standinEntry07, standinEntry01,
                                     standinEntry1F, standinEntry2C, standinEntryBrk};
    const u32 ncount = standinDebug.debug_log ? 14u : 9u;
    const u64 words = info.size / 4;
    u32 found = 0;
    u32 brk_seen = 0;

    Service ro = {0};
    inst_rc_ro = openRo(&ro);
    if (R_FAILED(inst_rc_ro)) return 0;
    inst_rc_attach = kaihenAttachProcess(&ro);
    if (R_FAILED(inst_rc_attach)) {
        serviceClose(&ro);
        return 0;
    }

    if (info.perm & Perm_R) {
        const u32* code = (const u32*)(uintptr_t)info.addr;
        for (u64 k = 0; k < words; k++) {
            const u32 word = code[k];
            if (standinDebug.debug_log && word == 0xD4200000u && brk_seen < 4) {
                if (found == MAX_SITES) { inst_found = found; serviceClose(&ro); return 0; }
                work.sites[found] = info.addr + k * 4;
                work.numbers[found++] = 14u;
                brk_seen++;
                continue;
            }
            if ((word & 0xFFE0001Fu) != 0xD4000001u) continue;
            const u32 n = (word >> 5) & 0xFFFF;
            u32 which = 0;
            while (which < ncount && numbers[which] != n) which++;
            if (which == ncount) continue;
            if (found == MAX_SITES) { inst_found = found; serviceClose(&ro); return 0; }
            work.sites[found] = info.addr + k * 4;
            work.numbers[found++] = which;
        }
    } else {
        /* XOM (Perm_X without Perm_R): read code pages safely via ro:dmnt and close handles immediately */
        Service hen = {0}, dmnt = {0};
        Handle proc_h = INVALID_HANDLE;
        static u32 xom_page[16384];  /* 64 KiB read window (in .bss) */
        int xom_abort = 0;
        if (R_SUCCEEDED(kaihenOpenHomebrewSession(&ro, &hen))) {
            if (R_SUCCEEDED(henGetProcessHandle(&hen, &proc_h)) && proc_h != INVALID_HANDLE) {
                if (R_SUCCEEDED(kaihenOpenProcessMemoryService(&dmnt))) {
                    for (u64 off = 0; off < info.size && !xom_abort; off += sizeof xom_page) {
                        u64 chunk = info.size - off;
                        if (chunk > sizeof xom_page) chunk = sizeof xom_page;
                        if (R_FAILED(kaihenReadApplicationMemory(&dmnt, proc_h, info.addr + off, xom_page, (size_t)chunk))) {
                            xom_abort = 1;
                            break;
                        }
                        u64 cw = chunk / 4;
                        for (u64 k = 0; k < cw; k++) {
                            const u32 word = xom_page[k];
                            if ((word & 0xFFE0001Fu) != 0xD4000001u) continue;
                            const u32 n = (word >> 5) & 0xFFFF;
                            u32 which = 0;
                            while (which < ncount && numbers[which] != n) which++;
                            if (which == ncount) continue;
                            if (found == MAX_SITES) { inst_found = found; xom_abort = 1; break; }
                            work.sites[found] = info.addr + off + k * 4;
                            work.numbers[found++] = which;
                        }
                    }
                    serviceClose(&dmnt);
                }
                svcCloseHandle(proc_h);
            }
            serviceClose(&hen);
        }
        if (xom_abort) { serviceClose(&ro); return 0; }
    }
    inst_found = found;
    if (!found) { serviceClose(&ro); return 0; }

    inst_stage = 3;
    const u64 tramp = (u64)(uintptr_t)standinTrampolines;
    for (u32 k = 0; k < found; k++) {
        const u64 t = tramp + 16 * k;
        const u64 entry = (u64)(uintptr_t)entries[work.numbers[k]];
        if (!branchFits(work.sites[k], t) || !branchFits(t + 12, work.sites[k] + 4) ||
            !branchFits(t + 4, entry)) {
            serviceClose(&ro);
            return 0;
        }
    }

    inst_stage = 6;
    /* Write trampolines in chunks <= KAIHEN_CODE_WRITE_MAX_RANGE_SIZE (0x1000 B = 256 trampolines) */
    Result rc = 0;
    for (u32 base = 0; base < found && R_SUCCEEDED(rc); base += 256u) {
        u32 cnt = found - base;
        if (cnt > 256u) cnt = 256u;
        u32* tp = work.tramp_payload;
        for (u32 k = 0; k < 4 * cnt; k++) *tp++ = 0xD4200000u;
        for (u32 k = 0; k < cnt; k++) {
            const u32 idx = base + k;
            const u64 t = tramp + 16 * idx;
            *tp++ = 0xA9BF7BFDu;  // stp x29, x30, [sp, #-16]!
            *tp++ = branch(t + 4, (u64)(uintptr_t)entries[work.numbers[idx]], 1);
            *tp++ = 0xA8C17BFDu;  // ldp x29, x30, [sp], #16
            *tp++ = branch(t + 12, work.sites[idx] + 4, 0);
        }
        KaihenCodeWrite tw = {tramp + 16 * base, 16 * cnt, KaihenCodeWriteFlag_CheckExpected};
        rc = kaihenWriteCode(&ro, &tw, 1, work.tramp_payload, 2 * 16 * cnt, 0);
    }
    inst_rc_tramp = rc;
#ifdef STANDIN_DIAG
    diag_found = found, diag_site = work.sites[0], diag_tramp = tramp;
    diag_rc_ro = inst_rc_ro, diag_rc_attach = inst_rc_attach, diag_rc_tramp = rc;
    if (STANDIN_DIAG == 5) {
        serviceClose(&ro);
        return 0;
    }
#endif
    if (R_SUCCEEDED(rc)) {
        inst_stage = 7;
        /* Chunk site writes <= KAIHEN_CODE_WRITE_MAX_RANGES (64) per kaihenWriteCode call! */
        for (u32 base = 0; base < found && R_SUCCEEDED(rc); base += KAIHEN_CODE_WRITE_MAX_RANGES) {
            u32 cnt = found - base;
            if (cnt > KAIHEN_CODE_WRITE_MAX_RANGES) cnt = KAIHEN_CODE_WRITE_MAX_RANGES;
            for (u32 k = 0; k < cnt; k++) {
                const u32 idx = base + k;
                work.writes[k] = (KaihenCodeWrite){work.sites[idx], 4, KaihenCodeWriteFlag_CheckExpected};
                const u32 num = numbers[work.numbers[idx]];
                work.site_payload[2 * k] = (num == 0xFFu) ? 0xD4200000u : svcWord(num);
                work.site_payload[2 * k + 1] = branch(work.sites[idx], tramp + 16 * idx, 0);
            }
            rc = kaihenWriteCode(&ro, work.writes, cnt, work.site_payload, 8 * cnt, 0);
        }
        inst_rc_sites = rc;
#ifdef STANDIN_DIAG
        diag_rc_sites = rc;
#endif
    }
    if (R_SUCCEEDED(rc)) inst_stage = 8;
    serviceClose(&ro);
    return R_SUCCEEDED(rc);
}

/// Opens HEN resources at init: borrowed hen_sm (Tier 2 offline service escalation)
/// and SD card filesystem (Direct Saves, AOC/S2E images, and/or debug logging).
static void savesOpen(int force_sd) {
    const int want_saves = standinSaves.dir[0] != 0;
    const int want_aoc = standinAoc.active && (standinAoc.count > 0 || standinAoc.p0_romfs[0] != 0);
    const int want_dbg = (standinDebug.debug_log != 0) || force_sd;
    const int want_sm = (standinHost.flags & HST_FLAG_HEN_SM) != 0;
    if (!want_saves && !want_aoc && !want_dbg && !want_sm) return;
    if (want_saves) save_state = 2;
    Service ro = {0}, hen = {0}, root = {0}, sd = {0};
    if (R_FAILED(openRo(&ro))) return;
    if (R_FAILED(kaihenAttachProcess(&ro))) {
        serviceClose(&ro);
        return;
    }
    Result rc = kaihenOpenHomebrewSession(&ro, &hen);
    serviceClose(&ro);
    if (R_FAILED(rc)) return;
    if (want_sm) {
        Handle sm_h = INVALID_HANDLE;
        if (R_SUCCEEDED(henGetServiceManager(&hen, &sm_h)) && sm_h != INVALID_HANDLE) {
            hen_sm_handle = sm_h;
        }
    }
    if (!want_saves && !want_aoc && !want_dbg) {
        serviceClose(&hen);
        return;
    }
    Handle root_handle = INVALID_HANDLE;
    rc = henGetFilesystemRoot(&hen, &root_handle);
    serviceClose(&hen);
    if (R_FAILED(rc)) return;
    serviceCreate(&root, root_handle);
    rc = serviceDispatch(&root, 18, .out_num_objects = 1, .out_objects = &sd);  // OpenSdCardFileSystem
    serviceClose(&root);
    if (R_FAILED(rc)) return;
    save_sd = sd.session;
    aoc_sd_ok = 1;
    if (want_saves) {
        save_state = 1;
        char dir[sizeof standinSaves.dir];
        for (u32 k = 0; k < sizeof dir; k++) dir[k] = standinSaves.dir[k];
        dir[sizeof dir - 1] = 0;
        /* Create intermediate parent directories (e.g. /vesper, /vesper/sd_saves, /vesper/sd_saves/<game>) */
        for (u32 k = 1; dir[k]; k++) {
            if (dir[k] == '/') {
                dir[k] = 0;
                saveMkdir(dir);
                dir[k] = '/';
            }
        }
        saveMkdir(dir);
    }
}

__attribute__((noinline)) static void dbgLogInitSummary(int patched) {
    dbgInitFile();
    if (!dbg_ready) return;
    char buf[200];
    u32 p = 0;
    p = dbgPutStr(buf, p, sizeof buf, patched ? "INIT OK stage=" : "FATAL install_fail stage=");
    p = dbgPutDec(buf, p, sizeof buf, inst_stage);
    p = dbgPutStr(buf, p, sizeof buf, " sites=");
    p = dbgPutDec(buf, p, sizeof buf, inst_found);
    p = dbgPutStr(buf, p, sizeof buf, " ro=");
    p = dbgPutHex(buf, p, sizeof buf, inst_rc_ro);
    p = dbgPutStr(buf, p, sizeof buf, " att=");
    p = dbgPutHex(buf, p, sizeof buf, inst_rc_attach);
    p = dbgPutStr(buf, p, sizeof buf, " tr=");
    p = dbgPutHex(buf, p, sizeof buf, inst_rc_tramp);
    p = dbgPutStr(buf, p, sizeof buf, " wr=");
    p = dbgPutHex(buf, p, sizeof buf, inst_rc_sites);
    p = dbgPutStr(buf, p, sizeof buf, " sav=");
    p = dbgPutDec(buf, p, sizeof buf, (u32)save_state);
    p = dbgPutStr(buf, p, sizeof buf, " aoc=");
    p = dbgPutDec(buf, p, sizeof buf, standinAoc.active ? standinAoc.count : 0);
    p = dbgPutStr(buf, p, sizeof buf, " hsm=");
    p = dbgPutDec(buf, p, sizeof buf, hen_sm_handle != INVALID_HANDLE ? 1u : 0u);
    p = dbgPutStr(buf, p, sizeof buf, " hst=");
    p = dbgPutHex(buf, p, sizeof buf, standinHost.active ? standinHost.flags : 0u);
    p = dbgPutStr(buf, p, sizeof buf, " rtld=");
    p = dbgPutDec(buf, p, sizeof buf, sdk_symtab ? 1u : 0u);
    if (p + 1 < sizeof buf) buf[p++] = '\n';
    dbgAppendRaw(buf, p);

    /* Snapshot live Host kernel memory/resource limits via svcGetInfo */
    u64 tot = 0, used = 0, nonsys = 0, sys = 0, alias_sz = 0, heap_sz = 0;
    svcGetInfo(&tot, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&nonsys, InfoType_TotalNonSystemMemorySize, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&sys, InfoType_SystemResourceSizeTotal, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&alias_sz, InfoType_AliasRegionSize, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&heap_sz, InfoType_HeapRegionSize, CUR_PROCESS_HANDLE, 0);
    p = 0;
    p = dbgPutStr(buf, p, sizeof buf, "MEM tot=");
    p = dbgPutDec(buf, p, sizeof buf, (u32)(tot >> 20));
    p = dbgPutStr(buf, p, sizeof buf, "MB used=");
    p = dbgPutDec(buf, p, sizeof buf, (u32)(used >> 20));
    p = dbgPutStr(buf, p, sizeof buf, "MB nonsys=");
    p = dbgPutDec(buf, p, sizeof buf, (u32)(nonsys >> 20));
    p = dbgPutStr(buf, p, sizeof buf, "MB sys=");
    p = dbgPutDec(buf, p, sizeof buf, (u32)(sys >> 20));
    p = dbgPutStr(buf, p, sizeof buf, "MB alias=");
    p = dbgPutDec(buf, p, sizeof buf, (u32)(alias_sz >> 30));
    p = dbgPutStr(buf, p, sizeof buf, "GB heap=");
    p = dbgPutDec(buf, p, sizeof buf, (u32)(heap_sz >> 30));
    p = dbgPutStr(buf, p, sizeof buf, "GB cpu=");
    p = dbgPutHex(buf, p, sizeof buf, (u32)allowed_cpu_mask);
    p = dbgPutStr(buf, p, sizeof buf, " prio=");
    p = dbgPutHex(buf, p, sizeof buf, (u32)(allowed_prio_mask >> 32));
    p = dbgPutStr(buf, p, sizeof buf, ":");
    p = dbgPutHex(buf, p, sizeof buf, (u32)allowed_prio_mask);
    if (p + 1 < sizeof buf) buf[p++] = '\n';
    dbgAppendRaw(buf, p);
}

#if defined(STANDIN_SDPROBE) || (defined(STANDIN_DIAG) && (STANDIN_DIAG == 4 || STANDIN_DIAG == 5))
// ---- a test build: does a game's module reach the SD card through HEN? ------
// (make SDPROBE=1.) A game's description has no SD card permission, but RO
// gives a module a HEN session (kaihenOpenHomebrewSession on an attached
// ldr:ro session), and HEN a clone of its file system root, with full access
// (henGetFilesystemRoot). This asks for each in turn and opens the SD card
// with it (fsp-srv OpenSdCardFileSystem, 18). What each step answered is
// written to sdmc:/nx2/standin-sd-probe.txt, which is the proof it got
// there: saves and add-on content could then be served from the card
// (SAVES.md, ADDONS.md). When the card isn't reached nothing can be written,
// so the game's start is held 6 seconds times the number of the step that
// failed (1 ldr:ro, 2 attach, 3 HEN session, 4 file system root, 5 SD card,
// 6 the file), to be told by the clock. Nothing else is touched.
static char probe_text[4096];
static u32 probe_used;
static void probeSay(const char* s) {
    for (; *s && probe_used < sizeof probe_text - 1; s++) probe_text[probe_used++] = *s;
}
static void probeHex(const char* what, u32 v) {
    probeSay(what);
    probeSay("0x");
    for (int shift = 28; shift >= 0; shift -= 4) {
        const char digit[2] = {"0123456789abcdef"[(v >> shift) & 15], 0};
        probeSay(digit);
    }
    probeSay("\n");
}
__attribute__((unused)) static void sdProbe(void) {
    u32 step = 0;
    Service ro = {0}, hen = {0}, root = {0}, sd = {0}, file = {0};
    Result rc = openRo(&ro);
    probeSay("standin SD probe: a game's module reaching the SD card through HEN\n");
    probeHex("ldr:ro through the SDK's sm: ", rc);
    if (R_FAILED(rc)) goto held;
    step = 1;
    rc = kaihenAttachProcess(&ro);
    probeHex("ldr:ro AttachProcess: ", rc);
    if (R_FAILED(rc)) {
        serviceClose(&ro);
        goto held;
    }
    step = 2;
    rc = kaihenOpenHomebrewSession(&ro, &hen);
    probeHex("ldr:ro GetHomebrewSession (a HEN session): ", rc);
    serviceClose(&ro);
    if (R_FAILED(rc)) goto held;
    step = 3;
    Handle root_handle = INVALID_HANDLE;
    rc = henGetFilesystemRoot(&hen, &root_handle);
    probeHex("HEN GetFilesystemRoot: ", rc);
    serviceClose(&hen);
    if (R_FAILED(rc)) goto held;
    serviceCreate(&root, root_handle);
    step = 4;
    rc = serviceDispatch(&root, 18, .out_num_objects = 1, .out_objects = &sd);
    probeHex("fsp-srv OpenSdCardFileSystem: ", rc);
    serviceClose(&root);
    if (R_FAILED(rc)) goto held;
    step = 5;
    probeSay("the SD card is open from inside the game: saves and add-on content can be served from it\n");
    static char path[0x301] = "/nx2/standin-sd-probe.txt";
    const struct {
        u32 option;
        u64 size;
    } make = {0, 0};
    serviceDispatch(&sd, 1, .buffer_attrs = {SfBufferAttr_HipcPointer | SfBufferAttr_In},
                    .buffers = {{path, sizeof path}});  // DeleteFile (an earlier report)
    serviceDispatchIn(&sd, 0, make, .buffer_attrs = {SfBufferAttr_HipcPointer | SfBufferAttr_In},
                      .buffers = {{path, sizeof path}});  // CreateFile
    const u32 mode = FsOpenMode_Write | FsOpenMode_Append;
    rc = serviceDispatchIn(&sd, 8, mode, .buffer_attrs = {SfBufferAttr_HipcPointer | SfBufferAttr_In},
                           .buffers = {{path, sizeof path}}, .out_num_objects = 1, .out_objects = &file);  // OpenFile
    if (R_SUCCEEDED(rc)) {
        const struct {
            u32 option;
            u32 pad;
            s64 offset;
            u64 size;
        } write = {FsWriteOption_Flush, 0, 0, probe_used};
        rc = serviceDispatchIn(&file, 1, write, .buffer_attrs = {SfBufferAttr_HipcMapAlias | SfBufferAttr_In | SfBufferAttr_HipcMapTransferAllowsNonSecure},
                               .buffers = {{probe_text, probe_used}});  // Write
        serviceClose(&file);
        if (R_SUCCEEDED(rc)) step = 6;
    }
    serviceClose(&sd);
held:
    if (step < 6) svcSleepThread(6000000000ull * (step + 1));
}
#endif
#if defined(STANDIN_DIAG) && (STANDIN_DIAG == 4 || STANDIN_DIAG == 5)
// (builds 4 and 5: what the memory at an address is, for the report: its block's start and size, permission, type and attribute)
static void diagMemory(const char* what, u64 at) {
    MemoryInfo info = {0};
    u32 page = 0;
    const Result rc = svcQueryMemory(&info, &page, at);
    probeSay(what);
    probeSay("\n");
    probeHex("  query: ", rc);
    probeHex("  at (high): ", (u32)(at >> 32));
    probeHex("  at (low): ", (u32)at);
    probeHex("  block (high): ", (u32)(info.addr >> 32));
    probeHex("  block (low): ", (u32)info.addr);
    probeHex("  size (high): ", (u32)(info.size >> 32));
    probeHex("  size (low): ", (u32)info.size);
    probeHex("  perm: ", info.perm);
    probeHex("  type: ", info.type);
    probeHex("  attr: ", info.attr);
}
// (the card opened before anything is patched, through RO and HEN, and kept: the reports are then written by the module's own
// system calls, whatever became of the SDK's)
static Service diag_sd;
static u32 diagOpenSd(void) {
    Service ro = {0}, hen = {0}, root = {0};
    Result rc = openRo(&ro);
    if (R_FAILED(rc)) return rc;
    rc = kaihenAttachProcess(&ro);
    if (R_SUCCEEDED(rc)) rc = kaihenOpenHomebrewSession(&ro, &hen);
    serviceClose(&ro);
    if (R_FAILED(rc)) return rc;
    Handle root_handle = INVALID_HANDLE;
    rc = henGetFilesystemRoot(&hen, &root_handle);
    serviceClose(&hen);
    if (R_FAILED(rc)) return rc;
    serviceCreate(&root, root_handle);
    rc = serviceDispatch(&root, 18, .out_num_objects = 1, .out_objects = &diag_sd);  // OpenSdCardFileSystem
    serviceClose(&root);
    return rc;
}
// what was said so far, written to a file of the card (made anew)
static void diagWrite(const char* name) {
    static char path[0x301];
    u32 k = 0;
    for (; name[k] && k < sizeof path - 1; k++) path[k] = name[k];
    for (u32 z = k; z < sizeof path; z++) path[z] = 0;
    Service file = {0};
    const struct {
        u32 option;
        u64 size;
    } make = {0, 0};
    serviceDispatch(&diag_sd, 1, .buffer_attrs = {SfBufferAttr_HipcPointer | SfBufferAttr_In}, .buffers = {{path, sizeof path}});
    serviceDispatchIn(&diag_sd, 0, make, .buffer_attrs = {SfBufferAttr_HipcPointer | SfBufferAttr_In}, .buffers = {{path, sizeof path}});
    const u32 mode = FsOpenMode_Write | FsOpenMode_Append;
    if (R_FAILED(serviceDispatchIn(&diag_sd, 8, mode, .buffer_attrs = {SfBufferAttr_HipcPointer | SfBufferAttr_In},
                                   .buffers = {{path, sizeof path}}, .out_num_objects = 1, .out_objects = &file)))
        return;
    const struct {
        u32 option;
        u32 pad;
        s64 offset;
        u64 size;
    } write = {FsWriteOption_Flush, 0, 0, probe_used};
    serviceDispatchIn(&file, 1, write, .buffer_attrs = {SfBufferAttr_HipcMapAlias | SfBufferAttr_In | SfBufferAttr_HipcMapTransferAllowsNonSecure},
                      .buffers = {{probe_text, probe_used}});
    serviceClose(&file);
}
#endif

/// rtld runs this (DT_INIT) after it relocated the game's modules, before the
/// game's main.
__attribute__((visibility("hidden"))) void standinInit(void) {
#ifdef STANDIN_DIAG
    // (test builds, make DIAG=n. 1: the module is loaded and does nothing. 2: the SDK's calls are patched and each goes to the
    // kernel as it came; no service is stood in for and no saves are served. 3: RO is opened and the process attached, nothing
    // written. The saves' folder is never read by these: the tool is to swap the saves, with its option off)
    (void)standinSaves.title;  // (read, so that it stays in the file for the tool to find)
    // (a test build serves no saves: a game whose tool left them to the module is ended here, before it can save into the
    // title's own)
    if (standinSaves.dir[0]) svcExitProcess();
#if STANDIN_DIAG == 2
    install();
#elif STANDIN_DIAG == 4 || STANDIN_DIAG == 5
    // (4: as 2, with a report on the card of what the memory was before and after and what each write answered,
    // sdmc:/nx2/standin-sd-probe.txt. 5: the same with the trampolines written and the SDK's code left alone)
    const u64 sdk = (u64)(uintptr_t)nnSmGetServiceHandle;
    probeSay(STANDIN_DIAG == 5 ? "standin diag 5 (trampolines only)\n" : "standin diag 4 (patched, passed through)\n");
    const u32 sd_rc = diagOpenSd();
    if (sd_rc) {  // (no card, no report: held, so that it shows)
        svcSleepThread(8000000000ull);
        return;
    }
    diagMemory("before: the SDK's code", sdk);
    diagMemory("before: the trampolines", (u64)(uintptr_t)standinTrampolines);
    diagWrite("/nx2/standin-diag-1.txt");  // (before anything is written to the code)
    const int done = install();
    probeHex("install: ", (u32)done);
    probeHex("sites found: ", diag_found);
    probeHex("ldr:ro: ", diag_rc_ro);
    probeHex("attach: ", diag_rc_attach);
    probeHex("write, trampolines: ", diag_rc_tramp);
    probeHex("write, sites: ", diag_rc_sites);
    diagMemory("after: the SDK's code (the same address)", sdk);
    if (diag_site) {
        diagMemory("after: the first patched call", diag_site);
        probeHex("  its word now: ", rd32((const volatile u8*)(uintptr_t)diag_site));
    }
    diagMemory("after: the trampolines", diag_tramp ? diag_tramp : (u64)(uintptr_t)standinTrampolines);
    if (diag_tramp) {
        const volatile u8* t = (const volatile u8*)(uintptr_t)diag_tramp;
        probeHex("  its words now: ", rd32(t));
        probeHex("  ", rd32(t + 4));
        probeHex("  ", rd32(t + 8));
        probeHex("  ", rd32(t + 12));
    }
    diagWrite("/nx2/standin-diag-2.txt");  // (after the writes, before any patched call is made)
    // (then one of the SDK's patched calls, on purpose: sm asked for a session)
    probeSay("a patched call is made now (the SDK's sm)\n");
    diagWrite("/nx2/standin-diag-3.txt");
    Handle again = INVALID_HANDLE;
    Result call = nnSmInitialize();
    probeHex("sm Initialize: ", call);
    if (R_SUCCEEDED(call)) {
        static const char Name[] = "ldr:ro";
        call = nnSmGetServiceHandle(&again, Name, sizeof(Name) - 1);
        probeHex("sm GetServiceHandle: ", call);
        nnSmFinalize();
        if (R_SUCCEEDED(call)) svcCloseHandle(again);
    }
    probeSay("the patched calls came back\n");
    diagWrite("/nx2/standin-diag-4.txt");
#elif STANDIN_DIAG == 6
    // (6: all of build 2's code and data in the file, and at run time only what build 3 does: whether a game that closes with
    // build 2 closes for what the module holds, as it is loaded, or for what it does)
    static volatile int never;
    Service ro6 = {0};
    if (R_SUCCEEDED(openRo(&ro6))) {
        kaihenAttachProcess(&ro6);
        serviceClose(&ro6);
    }
    if (never) install();
#elif STANDIN_DIAG == 3
    Service ro = {0};
    if (R_SUCCEEDED(openRo(&ro))) {
        kaihenAttachProcess(&ro);
        serviceClose(&ro);
    }
#endif
    return;
#endif
    svcGetInfo(&allowed_cpu_mask, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&allowed_prio_mask, InfoType_PriorityMask, CUR_PROCESS_HANDLE, 0);
    sdkInitLookupOnce();
    const int patched = install();
    standin_no_ro = !patched;
    const int fatal_save = (standinSaves.dir[0] && !patched);
    savesOpen(fatal_save);
    if (standinDebug.debug_log || fatal_save) {
        dbgLogInitSummary(patched);
    }
    // (the saves were to be served from the card, so the tool didn't swap them: with the SDK's calls not patched the game would
    // save into the title's own. Ended here instead, before its main; the tool's option is to be turned off for this game)
    if (fatal_save) svcExitProcess();
#ifdef STANDIN_SDPROBE
    sdProbe();
#endif
}
