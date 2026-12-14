#pragma once
#include <windows.h>
#include <cstdint>

struct CallSiteHook {
    uintptr_t siteAddr = 0;
    void*     relay    = nullptr;
    uint8_t   orig[5]  = {};
    bool      active   = false;
};

// Allocates a 14-byte absolute-jump relay within +-2 GB of `nearAddr`
// and patches a verified 5-byte `E8 rel32` call instruction at `gameBase + siteRva`.
bool installCallSiteHook(
    CallSiteHook& hook,
    uintptr_t     gameBase,
    uint32_t      siteRva,
    uint32_t      expectedCalleeRva,
    void*         detourFn,
    const char*   name
);

// Restores the original 5 bytes at the call site.
void uninstallCallSiteHook(CallSiteHook& hook);

// Frees the shared near-relay page after all hooks are uninstalled.
void shutdownHookRelays();

// Safe memory probe using VirtualQuery.
bool isReadableWritable(const void* ptr, size_t size);
bool safeReadBytes(const void* src, void* dst, size_t size);
