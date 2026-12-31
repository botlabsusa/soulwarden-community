#pragma once

#include <cstddef>
#include <string_view>

#include "state/store.h"

// Phase 20B-2: the destinations of the teleporters of the main world (the option InteractTeleporter, action 82), compiled into
// the backend (teleporter_destinations.cpp, generated from the extracted level data).

namespace soulwarden::backend::gamedata {

struct TeleporterDestination {
    /** The placement UUID of the teleporter object (InteractionObject::key). */
    const char* key;
    state::WorldPosition destination;
};

/** @return The destination of the teleporter with this key, or null: no destination, or a refused teleporter. */
[[nodiscard]] const TeleporterDestination* teleporter_destination(std::string_view key);

/**
 * Phase 20: the Necropolis complex (b93dc1c6) is one object with 30 teleporter pads. @return The destination of the pad with
 * this slot (InteractionBound::slot), or null: not a pad of the Necropolis.
 */
[[nodiscard]] const state::WorldPosition* necropolis_pad_destination(std::uint32_t slot);

/** True: a teleporter with no single destination, or with a requirement the server cannot evaluate. */
[[nodiscard]] bool teleporter_refused(std::string_view key);

[[nodiscard]] std::size_t teleporter_destination_count();

} // namespace soulwarden::backend::gamedata
