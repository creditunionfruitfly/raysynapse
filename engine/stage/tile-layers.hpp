#pragma once

#include <engine/stage/stage.hpp>
#include <engine/world/tiles.hpp>

#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace engine::stage {
// One material per slot of the tile set. Keep visible fallback geometry
// separate. Call queue from the publish callback, then sync before drawing.
// Both devices order the texture edit after prior readers of the slot.
class TileLayers {
    Stage& stage;
    Model model;
    Map map;
    std::vector<std::string> materials;

  public:
    TileLayers(Stage& owner, Model pool, std::span<const std::string_view> names, Map which = Map::colour)
        : stage(owner), model(pool), map(which) {
        if (names.empty())
            throw std::invalid_argument("Tile layers need at least one material");
        materials.reserve(names.size());
        for (const auto name : names) {
            if (name.empty() || !stage.material(model, name) || std::ranges::find(materials, name) != materials.end())
                throw std::invalid_argument("Each tile slot needs a distinct material on the model");
            materials.emplace_back(name);
        }
    }

    // False preserves the image and the staging allowance. Reset room in
    // bytes at the start of the frame. Reserve the largest possible decoded
    // payload, even if the device supports a smaller block format.
    template <class Tile, class Read>
    bool queue(const world::TileSet<Tile, Read>& set, world::Ticket ticket, render::Texture&& image,
               std::uint64_t& room) {
        if (materials.size() != set.slots())
            throw std::invalid_argument("The tile set and material pool need the same number of slots");
        if (!set.current(ticket))
            return false;
        (void)render::map_detail::charge(image);
        const auto bytes = render::textureByteSize(render::selectTextureFormat(image.format, {}),
                                                   image.width, image.height, image.levels);
        if (bytes > room)
            return false;
        if (!stage.retexture(model, materials[ticket.slot], std::move(image), map))
            throw std::logic_error("The tile model was unloaded from its stage");
        room -= bytes;
        return true;
    }
};
} // namespace engine::stage
