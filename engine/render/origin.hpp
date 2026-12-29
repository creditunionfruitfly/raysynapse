#pragma once
// One additive translation for a frame boundary. Nothing in the render
// core depends on a device, a game loop or a particular physics provider.

#include <glm/vec3.hpp>
#include <cmath>
#include <ranges>
#include <stdexcept>
#include <type_traits>

#define RAYSYNAPSE_SHIFT_ORIGIN 1

namespace engine {
namespace origin::detail {
template <bool check, class T> void visit(T& value, glm::vec3 by) {
    static_assert(!std::is_const_v<T>, "Pass mutable owners to shiftOrigin, not borrowed const views");
    if constexpr (check && requires { checkOrigin(value, by); })
        checkOrigin(value, by);
    if constexpr (std::is_same_v<T, glm::vec3>) {
        if constexpr (!check)
            value += by;
    } else if constexpr (requires { moveOrigin(value, by); }) {
        if constexpr (!check)
            moveOrigin(value, by);
    } else if constexpr (std::ranges::forward_range<T>) {
        for (auto& item : value)
            visit<check>(item, by);
    } else {
        // Also accepts optional physics worlds without pulling in any of their headers.
        static_assert(requires { value.shift(by); }, "Pass a position, a participant or a range of them");
        if constexpr (!check)
            value.shift(by);
    }
}
} // namespace origin::detail

// Between frames, add the same displacement in metres to each caller-owned
// system, including both sides of motion history. Pass each owner once. A
// non-finite displacement or an invalid participant fails before anything
// moves. A custom type can supply a non-throwing moveOrigin(T&, glm::vec3)
// and an optional checkOrigin(T&, glm::vec3) in its namespace.
template <class... T> void shiftOrigin(glm::vec3 by, T&... participants) {
    if (!(std::isfinite(by.x) && std::isfinite(by.y) && std::isfinite(by.z)))
        throw std::invalid_argument("shiftOrigin needs a finite displacement in metres");
    if (by == glm::vec3(0))
        return;
    (origin::detail::visit<true>(participants, by), ...);
    (origin::detail::visit<false>(participants, by), ...);
}
} // namespace engine
