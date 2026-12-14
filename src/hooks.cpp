#include "hooks.h"
#include "main.h"

#include <cstdio>
#include <cstring>

namespace {

uint8_t* g_relayPage = nullptr;
size_t   g_relayUsed = 0;
constexpr size_t kRelayPageSize = 4096;
constexpr size_t kRelaySlotSize = 16;

void* allocNearRelay(uintptr_t targetAddr) {
    if (g_relayPage) {
        intptr_t diff = static_cast<intptr_t>(reinterpret_cast<uintptr_t>(g_relayPage + g_relayUsed) - (targetAddr + 5));
        if (diff >= INT32_MIN + 64 && diff <= INT32_MAX - 64 && g_relayUsed + kRelaySlotSize <= kRelayPageSize) {
            void* slot = g_relayPage + g_relayUsed;
            g_relayUsed += kRelaySlotSize;
            return slot;
        }
    }

    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    const uintptr_t gran = si.dwAllocationGranularity ? si.dwAllocationGranularity : 0x10000;
    const uintptr_t base = targetAddr & ~(gran - 1);

    // Search outward from targetAddr within +-1.5 GB in 64 KB steps.
    constexpr uintptr_t kMaxSpan = 0x60000000ULL;
    for (uintptr_t delta = gran; delta < kMaxSpan; delta += gran) {
        uintptr_t candidates[2] = {
            base + delta,
            (base > delta) ? (base - delta) : 0
        };
        for (uintptr_t addr : candidates) {
            if (addr < 0x10000) continue;
            void* mem = VirtualAlloc(reinterpret_cast<void*>(addr), kRelayPageSize,
                                     MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
            if (!mem) continue;
            intptr_t diff = static_cast<intptr_t>(reinterpret_cast<uintptr_t>(mem) - (targetAddr + 5));
            if (diff >= INT32_MIN + 64 && diff <= INT32_MAX - 64) {
                g_relayPage = static_cast<uint8_t*>(mem);
                g_relayUsed = kRelaySlotSize;
                return g_relayPage;
            }
            VirtualFree(mem, 0, MEM_RELEASE);
        }
    }
    return nullptr;
}

bool patchBytes(uintptr_t addr, const void* bytes, size_t len) {
    DWORD oldProt = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(addr), len, PAGE_EXECUTE_READWRITE, &oldProt)) {
        return false;
    }
    std::memcpy(reinterpret_cast<void*>(addr), bytes, len);
    DWORD dummy = 0;
    VirtualProtect(reinterpret_cast<void*>(addr), len, oldProt, &dummy);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<const void*>(addr), len);
    return true;
}

} // namespace

bool safeReadBytes(const void* src, void* dst, size_t size) {
    SIZE_T read = 0;
    return ReadProcessMemory(GetCurrentProcess(), src, dst, size, &read) && read == size;
}

bool isReadableWritable(const void* ptr, size_t size) {
    if (!ptr || size == 0) return false;
    uintptr_t cur = reinterpret_cast<uintptr_t>(ptr);
    uintptr_t end = cur + size;
    if (end < cur) return false;
    while (cur < end) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (!VirtualQuery(reinterpret_cast<const void*>(cur), &mbi, sizeof(mbi))) return false;
        if (mbi.State != MEM_COMMIT) return false;
        DWORD p = mbi.Protect & 0xFF;
        if (p != PAGE_READWRITE && p != PAGE_WRITECOPY && p != PAGE_EXECUTE_READWRITE && p != PAGE_EXECUTE_WRITECOPY) {
            return false;
        }
        uintptr_t regionEnd = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
        if (regionEnd <= cur) return false;
        cur = regionEnd;
    }
    return true;
}

bool installCallSiteHook(
    CallSiteHook& hook,
    uintptr_t     gameBase,
    uint32_t      siteRva,
    uint32_t      expectedCalleeRva,
    void*         detourFn,
    const char*   name
) {
    if (hook.active) return true;

    const uintptr_t site = gameBase + siteRva;
    const uintptr_t expectedTarget = gameBase + expectedCalleeRva;

    uint8_t orig[5] = {};
    if (!safeReadBytes(reinterpret_cast<const void*>(site), orig, 5)) {
        char buf[192];
        std::snprintf(buf, sizeof(buf), "[TsunamiMod] %s: failed to read site 0x%llX",
                      name, static_cast<unsigned long long>(site));
        logLine(buf);
        return false;
    }
    if (orig[0] != 0xE8) {
        char buf[192];
        std::snprintf(buf, sizeof(buf), "[TsunamiMod] %s: site byte mismatch (got 0x%02X, expected 0xE8)",
                      name, orig[0]);
        logLine(buf);
        return false;
    }

    int32_t origRel = 0;
    std::memcpy(&origRel, orig + 1, sizeof(origRel));
    const uintptr_t actualTarget = site + 5 + static_cast<intptr_t>(origRel);
    if (actualTarget != expectedTarget) {
        char buf[224];
        std::snprintf(buf, sizeof(buf), "[TsunamiMod] %s: target mismatch (got 0x%llX, expected 0x%llX)",
                      name, static_cast<unsigned long long>(actualTarget),
                      static_cast<unsigned long long>(expectedTarget));
        logLine(buf);
        return false;
    }

    void* relay = allocNearRelay(site);
    if (!relay) {
        char buf[192];
        std::snprintf(buf, sizeof(buf), "[TsunamiMod] %s: failed to allocate near relay", name);
        logLine(buf);
        return false;
    }

    // 14-byte absolute jump: FF 25 00 00 00 00 <uint64_t detourFn>
    uint8_t stub[14] = { 0xFF, 0x25, 0x00, 0x00, 0x00, 0x00 };
    uint64_t target64 = reinterpret_cast<uint64_t>(detourFn);
    std::memcpy(stub + 6, &target64, sizeof(target64));
    std::memcpy(relay, stub, sizeof(stub));
    FlushInstructionCache(GetCurrentProcess(), relay, sizeof(stub));

    intptr_t rel64 = static_cast<intptr_t>(reinterpret_cast<uintptr_t>(relay) - (site + 5));
    int32_t newRel = static_cast<int32_t>(rel64);
    uint8_t callPatch[5] = { 0xE8 };
    std::memcpy(callPatch + 1, &newRel, sizeof(newRel));

    if (!patchBytes(site, callPatch, 5)) {
        char buf[192];
        std::snprintf(buf, sizeof(buf), "[TsunamiMod] %s: failed to patch site 0x%llX",
                      name, static_cast<unsigned long long>(site));
        logLine(buf);
        return false;
    }

    hook.siteAddr = site;
    hook.relay    = relay;
    std::memcpy(hook.orig, orig, 5);
    hook.active   = true;

    char buf[224];
    std::snprintf(buf, sizeof(buf), "[TsunamiMod] Hooked %s (site +0x%X -> relay 0x%llX)",
                  name, siteRva, static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(relay)));
    logLine(buf);
    return true;
}

void uninstallCallSiteHook(CallSiteHook& hook) {
    if (!hook.active) return;
    patchBytes(hook.siteAddr, hook.orig, 5);
    hook.active = false;
}

void shutdownHookRelays() {
    if (g_relayPage) {
        VirtualFree(g_relayPage, 0, MEM_RELEASE);
        g_relayPage = nullptr;
        g_relayUsed = 0;
    }
}
