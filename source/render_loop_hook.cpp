#include <cstdint>
#include <cstring>

#include "render_loop_hook.h"

namespace render_loop_hook {
namespace {

bool ResolveRelativeCall(const std::uint8_t* instruction, const void* expectedTarget) {
    if (instruction == nullptr || expectedTarget == nullptr || instruction[0] != 0xE8) {
        return false;
    }

    std::int32_t relative = 0;
    std::memcpy(&relative, instruction + 1, sizeof(relative));
    const auto actualTarget = reinterpret_cast<std::uintptr_t>(instruction + 5)
        + static_cast<std::intptr_t>(relative);
    return actualTarget == reinterpret_cast<std::uintptr_t>(expectedTarget);
}

bool IsInsideModule(const void* address, const void* moduleBase, std::size_t moduleSize) {
    if (address == nullptr || moduleBase == nullptr || moduleSize == 0) {
        return false;
    }

    const auto value = reinterpret_cast<std::uintptr_t>(address);
    const auto begin = reinterpret_cast<std::uintptr_t>(moduleBase);
    return value >= begin && value - begin < moduleSize;
}

bool MatchesContinuation(
    const std::uint8_t* post,
    const void* expectedFollowingObject,
    const void* expectedFollowingCallTarget,
    const void* moduleBase,
    std::size_t moduleSize) {
    // mov ecx,[absolute]; test ecx,ecx; je +5; call next draw.
    static constexpr std::uint8_t kContinuationPrefix[] = {0x8B, 0x0D};
    static constexpr std::uint8_t kContinuationTail[] = {
        0x85, 0xC9, 0x74, 0x05, 0xE8};
    if (std::memcmp(post, kContinuationPrefix, sizeof(kContinuationPrefix)) != 0
        || std::memcmp(post + 6, kContinuationTail, sizeof(kContinuationTail)) != 0) {
        return false;
    }

    std::uintptr_t followingObject = 0;
    std::memcpy(&followingObject, post + 2, sizeof(followingObject));
    return followingObject == reinterpret_cast<std::uintptr_t>(expectedFollowingObject)
        && IsInsideModule(expectedFollowingObject, moduleBase, moduleSize)
        && IsInsideModule(expectedFollowingCallTarget, moduleBase, moduleSize)
        && ResolveRelativeCall(post + 10, expectedFollowingCallTarget);
}

}  // namespace

bool MatchesPostCallSite(
    const void* postTarget,
    const void* healthLoopTarget,
    const void* labelLoopTarget,
    const void* followingObject,
    const void* followingCallTarget,
    const void* moduleBase,
    std::size_t moduleSize) {
    if (!IsInsideModule(postTarget, moduleBase, moduleSize)
        || !IsInsideModule(healthLoopTarget, moduleBase, moduleSize)
        || !IsInsideModule(labelLoopTarget, moduleBase, moduleSize)
        || !IsInsideModule(followingObject, moduleBase, moduleSize)
        || !IsInsideModule(followingCallTarget, moduleBase, moduleSize)) {
        return false;
    }

    const auto* const post = static_cast<const std::uint8_t*>(postTarget);
    const auto* const begin = static_cast<const std::uint8_t*>(moduleBase);
    if (post < begin + 10 || static_cast<std::size_t>(post - begin) + 15 > moduleSize) {
        return false;
    }

    if (!ResolveRelativeCall(post - 10, healthLoopTarget)
        || !ResolveRelativeCall(post - 5, labelLoopTarget)
        || !MatchesContinuation(
            post, followingObject, followingCallTarget, moduleBase, moduleSize)) {
        return false;
    }

    return true;
}

bool MatchesSuppressedPostCallSite(
    const void* postTarget,
    const void* followingObject,
    const void* followingCallTarget,
    const void* moduleBase,
    std::size_t moduleSize) {
    if (!IsInsideModule(postTarget, moduleBase, moduleSize)) {
        return false;
    }

    const auto* const post = static_cast<const std::uint8_t*>(postTarget);
    const auto* const begin = static_cast<const std::uint8_t*>(moduleBase);
    if (post < begin + 10 || static_cast<std::size_t>(post - begin) + 15 > moduleSize
        || !MatchesContinuation(
            post, followingObject, followingCallTarget, moduleBase, moduleSize)) {
        return false;
    }

    for (std::size_t i = 1; i <= 10; ++i) {
        if (post[-static_cast<std::ptrdiff_t>(i)] != 0x90) {
            return false;
        }
    }
    return true;
}

}  // namespace render_loop_hook
