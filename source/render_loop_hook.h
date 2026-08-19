#pragma once

#include <cstddef>

namespace render_loop_hook {

// Проверяет каноническую границу внутри render-pass сразу после штатных
// health/label циклов. Тела циклов отдельно не проверяются: сторонний renderer
// может заменить их входы на RET, не меняя ABI/layout выбранной версии.
bool MatchesPostCallSite(
    const void* postTarget,
    const void* healthLoopTarget,
    const void* labelLoopTarget,
    const void* followingObject,
    const void* followingCallTarget,
    const void* moduleBase,
    std::size_t moduleSize);

// Arizona может убрать оба соседних CALL как точные 10 NOP, сохранив post.
// Профиль намеренно не принимает смешанное или частично изменённое окно.
bool MatchesSuppressedPostCallSite(
    const void* postTarget,
    const void* followingObject,
    const void* followingCallTarget,
    const void* moduleBase,
    std::size_t moduleSize);

}  // namespace render_loop_hook
