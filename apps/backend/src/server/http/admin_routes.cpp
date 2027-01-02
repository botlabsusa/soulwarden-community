#include <algorithm>
#include <limits>
#include <sqlite3.h>
#include <filesystem>
#include <ctime>
#include <cstdlib>
#include <optional>
#include <string>
#include <utility>

#include <nlohmann/json.hpp>

#include "core/logging/log.h"
#include "server/http/admin_access.h"
#include "server/http/character_commands.h"
#include "server/http/routes.h"
#include "world/solo_exchange.h"
#include "service/guest_auth.h"
#include "gamedata/travel_places.h"
#include "world/solo_tuning.h"
#include "world/mutators.h"

// The admin interface: the routes of the tool window of the game hook. Each start of the
// backend has them when the launcher gave it a token (admin_access.h): they are a function for
// the user, not diagnostics, and they need no harness gate.
//
//   GET  /admin/v1/state[?character=ID]
//        The characters of the account of the token, and the state of one of them: the level,
//        the experience, the attributes, the coin, the bag, the equipment, the weapon
//        masteries, and the trade skills. With no id: the character of the account that a
//        session plays, or that is in the world, or the first one.
//   POST /admin/v1/commands
//        One command for one character: {"command": NAME, "character": ID, "args": {...}}.
//        NAME and the members of "args":
//          give_item           item (the ItemID text), quantity, gearScore, perks (stage 1.3b:
//                              up to five perk ids with "," between them; a gem is one of them)
//          remove_item         slot (a slot of the bag), quantity
//          set_coin            amount (hundredths of a coin)
//          set_level           level (a level of the screen)
//          add_experience      amount
//          set_attribute       attribute (constitution, focus, strength, dexterity,
//                              intelligence), value
//          set_weapon_mastery  weapon ("SwordAbilityTable" or "sword"), level (1 to 20: each
//                              level above 1 gives one mastery point), experience
//          set_trade_skill     skill ("Mining"), level, experience
//          assign_node         weapon, node (the id text of a node of the tree): one mastery
//                              point on the node, with the rules of a request of a client
//          set_ability_bar     weapon, slot (0 to 2), ability (the id text of an active node
//                              of the character, or "none")
//          reset_cooldowns     no argument: each cooldown of the abilities of the character ends
//          cast_ability        place (0 to 2), yaw (degrees from north to the east): the press of a key
//                              of the bar (stage 3.3b-S2a), with the checks of a press of a client
//          end_spells          no argument: each spell entity of the character ends (stage 3.3b-S2a)
//          shoot               yaw (degrees from north to the east), pitch (degrees, up), heavy (0 or 1): a shot of the
//                              weapon in the hand (stage 3.3b-S3), with the rules, the flight, and the hit of a shot
//                              of a client
//          spawn_creature      kind (an id of the creature data), level, dx, dy, dz, yaw: a
//                              creature near the character (3 m to the north with no place)
//          remove_creature     creature (the id of a creature: 16 hexadecimal digits)
//          set_creature_health creature, and health or percent
//          kill_creature       creature
//          reset_creatures     no argument: each spawn point that waits is free again
//          travel              place (the id of a travel place), or x, y, z (a position in
//                              meters): the character goes to the place. A character that is
//                              in the world is there at once; for a character that is not in
//                              the world, its row gets the place
//          heal                no argument: the full health (a dead character lives again)
//          set_creatures_ignore ignore (1 or 0): the creatures ignore the character
//          set_force_loot      force (1 or 0): each kill of the character drops loot and coin
//                              (the loot switch, stage 3.5a)
//          set_item_perks      slot, container (bag or paperdoll), perks (the form of give_item):
//                              the perks of an item of the character (stage 1.3b)
//          use_item            slot, container (bag or paperdoll): the use of a consumable
//                              (stage 1.3b), with the rule of a request of a client
//          set_rune_charge     percent (0 to 100): the heart rune charge (stage 1.3b)
//          activate_rune       no argument: the key of the heart rune (stage 1.3b)
//          apply_status        status, and when necessary seconds, potency, count: a status
//                              effect on the character (stage 3.3b-S1, world/statuses.h)
//          remove_status       status (an id, or all): the status ends (stage 3.3b-S1)
//          set_object_enabled  object (the key of an object of the interaction data), enabled (1 or 0): each Interact
//                              component of the object is on or off (stage 2.5a); only an object 30 m or less from
//                              the character (the list "interactions" of the state)
//          cancel_interaction  no argument: the committed interaction of the character ends (stage 2.5a; its client
//                              gets 3746)
//          clear_chest_claim   chest (the placement key of a chest): the loot claim of the character on it goes away
//                              (stage 3.5b.1): the character can open the chest again
//          set_world_time      time ("HH:MM" or "HH:MM:SS"): the time of the day of the whole world (stage 2.2): each
//                              player gets it; the character of the command names who gives it
//          apply_backstory     template (a backstory template of the quest data, Level60_PTR): its achievements and its start
//                              objectives (stage 1.8a, decision D2 option C), not its level, items, or faction
//          abandon_quest       instance (16 hexadecimal digits): the abandon of an active quest (stage 1.8c: the undo of its
//                              achievement actions, the return of its items, its pin; CanBeAbandoned 0 gives 409)
//          reset_quest         instance: the reset of an active quest (stage 1.8c: a new instance; the award rows stay)
//          quest_rewards       objective, territory: the reward join and the availability of an objective (stage 1.8d; a reader)
//          quest_places        no argument: the points of interest, the areas, and the trigger volumes at the position of the
//                              character, and its territory (stage QG3; a reader)
//          mission_board       mission, windows, territory (all optional): the board state, the town offers of now, and the missions of
//                              the character; with mission the next windows in which it is an offer (stage QG6a; a reader)
//          apply_preset        preset (the name of a build preset, bow-boltcaster), variant (pve or pvp; no value: the
//                              first variant): the whole build of the preset (stage B0): the equipment (the old items go
//                              into the bag), the level, the attributes, the masteries, the trees, the bars, and the
//                              consumables, in one transaction; a refused preset changes nothing (reply 409 with the cause)
//        remove_creature, set_creature_health, and kill_creature change only a creature of
//        the list of the character (150 m or less from it), and the character must be in the
//        world: a different creature gives the reply 404, and nothing changes.
//        The reply is the reply of the command of the common layer (character_commands.h):
//        200 with "applied":"world" or "applied":"stored", or 400 or 404 with a message.
//   GET  /admin/v1/catalog/items?q=TEXT[&limit=N][&offset=N]
//        The items of the item catalog whose id, type, or class has each word of the text.
//   GET  /admin/v1/catalog/creatures?q=TEXT[&limit=N][&offset=N]
//        The kinds of the creature data whose id, name, category, or family has each word.
//   GET  /admin/v1/catalog/places
//        The travel places of the game data: the id, the kind, the name, the territory, and the
//        position of each one.
//   GET  /admin/v1/catalog/presets
//        The build presets (stage B0): the name, the title, "enabled" (with the cause of a disabled
//        preset), the variants, and the content of each one.
//   GET  /admin/v1/catalog/backstories
//        The backstory templates of the quest data (stage 1.8a): the id, the name, the purpose, the level of the
//        template (not applied), and its start objectives with the mark "inData".
//   GET  /admin/v1/catalog/quest-support
//        The support manifest of the quests (stage 1.8e): each objective with its grants, gates, tasks, world content, rewards, and
//        the reasons of a block, the mission templates apart, and the counts of each history (docs/systems/quests.md).
//   GET  /admin/v1/catalog/encounters
//        The encounter recipes of the game data (stage QG5c2, docs/systems/encounters.md): each recipe with its key, its root, its
//        pattern, its quest events, and the causes of a refused recipe (empty: the runner takes it).
// The state of a character that is in the world also has the creatures near it (the member
// "creatures": each creature that is 150 m or less from the character, the nearest one first),
// and its interactions (the member "interactions", stage 2.5a: its committed interaction and the
// objects of the interaction data 30 m or less from it, with their state), and its chests (the member
// "chests", stage 3.5b.1: its loot claims and the chests 30 m or less from it), its gathering (the member "gathering", stage 3.6a), and its loot bags (the member "lootBags", stage 3.5b.2:
// its open bag and the items of its own part of each bag), its encounters (the member "encounters", stage QG5c2: the instances 200 m or
// less from it, its links, and the counts of the runner), and the world time (the member "worldTime", stage 2.2: the time, the phase,
// and the cycle of the world).
//
// Rules of each route:
// - The request has the token of this start in the header X-Soulwarden-Admin. With no token or
//   with a wrong token the reply is 401, with no data, and nothing changes.
// - A request with a service host (a request of the game, which the hook redirects) or with
//   an Origin header (a page of a browser) gets the reply 403.
// - The token is for one account. A command names a character id (roadmap, rule MP-9), and
//   the backend finds the account from the token, not from the request (rule MP-5): a
//   character of a different account gives the reply 404, as a character that is not there.
// - A command runs as a task of the world thread and calls the same function of the world as
//   the development route for it.

namespace soulwarden::backend::server::http {
namespace {

using nlohmann::json;
using commands::in_world;
using commands::message;

constexpr const char* kNoCharacter = "the account of this start has no character with this id";
constexpr std::size_t kSearchLimit = 200;
constexpr std::size_t kSearchDefault = 50;
/** Characters of a character id that a log line shows (the same as the mark of a session). */
constexpr std::size_t kLogIdLength = 8;

struct NamedCommand {
    const char* name;
    commands::Command command;
    /** Not null: the command is a creature command or an object command, which gets the rule of the admin interface. */
    commands::CreatureCommand creature{nullptr};
};

constexpr NamedCommand kCommands[] = {
    {"give_item", commands::give_item},
    {"remove_item", commands::remove_item},
    {"set_coin", commands::set_coin},
    {"list_titles", commands::list_titles},
    {"equip_title", commands::equip_title},
    {"set_level", commands::set_level},
    {"add_experience", commands::add_experience},
    {"set_attribute", commands::set_attribute},
    {"set_weapon_mastery", commands::set_weapon_mastery},
    {"set_trade_skill", commands::set_trade_skill},
    {"assign_node", commands::assign_node},
    {"reset_cooldowns", commands::reset_cooldowns},
    {"cast_ability", commands::cast_ability},
    {"end_spells", commands::end_spells},
    {"shoot", commands::shoot},
    {"set_ability_bar", commands::set_ability_bar},
    // The creature commands: the character of the command is the reference place.
    {"spawn_creature", nullptr, commands::spawn_creature},
    {"remove_creature", nullptr, commands::remove_creature},
    {"set_creature_health", nullptr, commands::set_creature_health},
    {"kill_creature", nullptr, commands::kill_creature},
    {"reset_creatures", nullptr, commands::reset_creatures},
    {"travel", commands::travel},
    {"heal", commands::heal},
    {"set_creatures_ignore", commands::set_creatures_ignore},
    {"set_force_loot", commands::set_force_loot},
    {"set_item_perks", commands::set_item_perks},
    {"use_item", commands::use_item},
    {"set_rune_charge", commands::set_rune_charge},
    {"activate_rune", commands::activate_rune},
    {"apply_status", commands::apply_status},
    {"remove_status", commands::remove_status},
    // The interaction commands (stage 2.5a): an object near the character, and its committed interaction.
    {"set_object_enabled", nullptr, commands::set_object_enabled},
    {"cancel_interaction", commands::cancel_interaction},
    // The chest command (stage 3.5b.1): a claim of the character.
    {"clear_chest_claim", commands::clear_chest_claim},
    // The world time (stage 2.2): a command for the whole world; the character names who gives it.
    {"set_world_time", commands::set_world_time},
    // The build presets (stage B0): the whole build of a preset in one task of the world and one transaction.
    {"apply_preset", commands::apply_preset},
    // The crafting (stage 3.7a): the plan of a recipe (no change) and the stop of a craft batch.
    {"craft_preview", commands::craft_preview},
    {"stop_craft", commands::stop_craft},
    // Stage 3.7b: the cooldown of a recipe of a character, and the seed of the generator of the world (a seeded craft batch). Harness
    // commands: they refuse with no harness gate of the process (code review of stage 3.7b, finding CR7B-R2).
    {"set_craft_cooldown", commands::set_craft_cooldown},
    {"set_craft_seed", commands::set_craft_seed},
    // Stage 3.7c: the balance of a currency of a character (Azoth: the perk upgrade and the currency ingredients of a craft).
    {"set_currency", commands::set_currency},
    // Stage 1.8a: a backstory template of the game data for the character (decision D2 option C): its achievements and its start
    // objectives. The user selects the template (GET /admin/v1/catalog/backstories).
    {"apply_backstory", commands::apply_backstory},
    // Stage 1.8c: the abandon and the reset of a quest of the character (the rules of the client messages 3836 and 5600).
    {"abandon_quest", commands::abandon_quest},
    {"reset_quest", commands::reset_quest},
    {"quest_rewards", commands::quest_rewards},
    {"quest_places", commands::quest_places},
    // Stage QG1: the territory standing of the character (the rules of a game reward) and a card choice (the rules of the message 4040).
    {"give_standing", commands::give_standing},
    {"choose_territory_card", commands::choose_territory_card},
    // Stage QG7: the faction of the character and the rank and the points of its reputation and tokens.
    {"set_faction", commands::set_faction},
    {"set_pvp_flag", commands::set_pvp_flag},
    {"join_pvp_mode", commands::join_pvp_mode},
    {"leave_pvp_mode", commands::leave_pvp_mode},
    {"pvp_mode_status", commands::pvp_mode_status},
    {"set_faction_progress", commands::set_faction_progress},
    // Stage QG6a: the board state, the offers, and the missions of the character (a reader).
    {"mission_board", commands::mission_board},
};

/** @return The text of a query value: "%XX" is one byte, and "+" is a space. */
std::string url_decode(const std::string& text) {
    const auto digit = [](char character) -> int {
        if (character >= '0' && character <= '9') return character - '0';
        if (character >= 'a' && character <= 'f') return character - 'a' + 10;
        if (character >= 'A' && character <= 'F') return character - 'A' + 10;
        return -1;
    };
    std::string decoded;
    decoded.reserve(text.size());
    for (std::size_t index = 0; index < text.size(); ++index) {
        if (text[index] == '+') {
            decoded += ' ';
        } else if (text[index] == '%' && index + 2 < text.size() && digit(text[index + 1]) >= 0 && digit(text[index + 2]) >= 0) {
            decoded += static_cast<char>(digit(text[index + 1]) * 16 + digit(text[index + 2]));
            index += 2;
        } else {
            decoded += text[index];
        }
    }
    return decoded;
}

/**
 * Checks who sends a request.
 * @return The Steam id of the account of its token, or no value with the reply in `refusal`.
 */
std::optional<std::string> caller(const AdminAccess& access, const RouteContext& context, service::HttpResponse& refusal) {
    const service::HttpRequest& request = context.request;
    if (!request.host.empty() || !request.header("Origin").empty()) {
        refusal = message(403, "forbidden");
        return std::nullopt;
    }
    auto steamId = access.steam_id(request);
    if (!steamId) {
        refusal = message(401, "no access");
    }
    return steamId;
}

/** @return True when the character is a character of the account of a Steam id. World thread. */
bool owns(world::World& target, const std::string& steamId, const std::string& character) {
    const auto account = target.store().find_account_of_steam_id(steamId);
    const auto row = account ? target.store().find_character(character) : std::nullopt;
    return row && row->personaId == account->personaId;
}

service::HttpResponse show_state(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    const auto steamId = caller(access, context, refusal);
    if (!steamId) {
        return refusal;
    }
    const std::string wanted = url_decode(commands::QueryArguments(context.request).text("character").value_or(""));
    return in_world(services, [steamId = *steamId, wanted](world::World& target) {
        const gamedata::ItemCatalog* catalog = target.options().itemCatalog;
        json reply{{"account", false},
                   {"characters", json::array()},
                   {"catalog", catalog != nullptr && catalog->loaded()},
                   {"revision", target.revision()}};
        const auto account = target.store().find_account_of_steam_id(steamId);
        if (!account) {
            // No login of this start made the account yet.
            return wanted.empty() ? json_reply(200, reply.dump()) : message(404, kNoCharacter);
        }
        reply["account"] = true;
        // With no id in the request: the character that a session plays, then one that is in
        // the world, then the first one of the account.
        std::string selected;
        int best = 0;
        for (const state::Character& character : target.store().list_characters(account->personaId)) {
            const world::Entity* entity = target.find_character(character.characterId);
            const auto progress = target.progress().view(character.characterId);
            reply["characters"].push_back({{"id", character.characterId},
                                           {"name", character.name},
                                           {"level", progress ? progress->progression.level : 1U},
                                           {"inWorld", entity != nullptr},
                                           {"session", entity != nullptr ? entity->owner : 0U}});
            const int score = entity == nullptr ? 1 : entity->owner != 0 ? 3 : 2;
            if (wanted.empty() ? score > best : character.characterId == wanted) {
                selected = character.characterId;
                best = score;
            }
        }
        if (!wanted.empty() && selected != wanted) {
            return message(404, kNoCharacter);
        }
        if (!selected.empty()) {
            const auto items = commands::items_view(target, selected);
            const auto progress = commands::progress_view(target, selected);
            if (items && progress) {
                reply["selected"] = selected;
                reply["items"] = *items;
                reply["progress"] = *progress;
                // The creatures near the character. The character of a different account never
                // gets here: the list above has only the characters of the account of the token.
                reply["creatures"] = commands::creatures_view(target, selected, commands::kAdminCreatureRange);
                // The place of the character, for the travel part of the tool window.
                if (const world::Entity* entity = target.find_character(selected)) {
                    reply["position"] = {entity->position.x, entity->position.y, entity->position.z};
                }
                // The health of the character, and if the creatures ignore it.
                reply["health"] = commands::health_json(target, selected);
                // The DLC of the character (stage 1.1b): the owned expansion with its limits, and the entitlements.
                if (const auto ownership = commands::ownership_view(target, selected)) {
                    reply["ownership"] = *ownership;
                }
                // The interactions of the character (stage 2.5a): its committed interaction and the objects near it.
                reply["interactions"] = commands::interactions_view(target, selected, commands::kAdminInteractionRange);
                // The persons near the character (stage 2.5c): their presence and the conversation state of the character.
                reply["persons"] = commands::persons_view(target, selected, commands::kAdminPersonRange);
                // The chests of the character (stage 3.5b.1): its claims and the chests near it.
                reply["chests"] = commands::chests_view(target, selected, commands::kAdminChestRange);
                reply["gathering"] = commands::gathering_view(target, selected, commands::kAdminGatheringRange);
                // The encounters near the character (stage QG5c2): each instance with its stage, its participants, and its members.
                reply["encounters"] = commands::encounters_view(target, selected, commands::kAdminEncounterRange);
                reply["crafting"] = commands::crafting_view(target, selected);
                // The quests of the character (stage 1.8a): each quest with its tasks, its pin, and the one-time grants.
                if (const auto quests = commands::quests_view(target, selected)) {
                    reply["quests"] = *quests;
                }
                // The loot bags of the character (stage 3.5b.2): its own parts only.
                reply["lootBags"] = commands::loot_bags_view(target, selected);
                // The world time (stage 2.2): one value for the whole world.
                reply["worldTime"] = commands::world_time_json(target);
            }
        }
        return json_reply(200, reply.dump());
    });
}

service::HttpResponse run_command(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    const auto steamId = caller(access, context, refusal);
    if (!steamId) {
        return refusal;
    }
    const json body = json::parse(context.request.body, nullptr, false);
    if (!body.is_object() || !body.contains("command") || !body["command"].is_string() || !body.contains("character")
        || !body["character"].is_string() || body["character"].get<std::string>().empty()
        || (body.contains("args") && !body["args"].is_object())) {
        return message(400, R"(the body must be {"command": NAME, "character": ID, "args": {...}})");
    }
    const std::string name = body["command"].get<std::string>();
    const std::string character = body["character"].get<std::string>();
    const auto found = std::find_if(std::begin(kCommands), std::end(kCommands), [&name](const NamedCommand& entry) {
        return name == entry.name;
    });
    if (found == std::end(kCommands)) {
        return message(400, "the admin interface has no command with this name");
    }
    static const json kNoArguments = json::object();
    const commands::JsonArguments arguments(body.contains("args") ? body["args"] : kNoArguments);
    // A creature command of the admin interface changes only a creature near the character of
    // the command (the creatures of the list of the state), and that character must be in the world.
    commands::WorldCommand step =
        found->creature != nullptr ? found->creature(character, arguments, commands::CreatureReach::nearCharacter, refusal)
                                   : found->command(character, arguments, refusal);
    if (!step) {
        return refusal;
    }
    return in_world(services, [steamId = *steamId, character, name, step = std::move(step)](world::World& target) {
        // The account comes from the token: a request cannot name an account.
        if (!owns(target, steamId, character)) {
            log::write("admin: command %s refused: the character is not a character of the account of this start", name.c_str());
            return message(404, kNoCharacter);
        }
        service::HttpResponse reply = step(target);
        log::write("admin: command %s for character %s: reply %d",
                   name.c_str(),
                   character.substr(0, kLogIdLength).c_str(),
                   reply.status);
        return reply;
    });
}

service::HttpResponse search_items(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    if (!caller(access, context, refusal)) {
        return refusal;
    }
    const commands::QueryArguments arguments(context.request);
    std::size_t limit = kSearchDefault;
    std::size_t offset = 0;
    if (arguments.text("limit")) {
        const auto value = arguments.integer("limit", 1, kSearchLimit);
        if (!value) {
            return message(400, "limit must be a number from 1 to 200");
        }
        limit = static_cast<std::size_t>(*value);
    }
    if (arguments.text("offset")) {
        const auto value = arguments.integer("offset", 0, 10000000);
        if (!value) {
            return message(400, "offset must be a number from 0 to 10000000");
        }
        offset = static_cast<std::size_t>(*value);
    }
    // The catalog does not change after the start of the backend: a read needs no world task.
    const gamedata::ItemCatalog* catalog = services.world.options().itemCatalog;
    json reply{{"loaded", catalog != nullptr && catalog->loaded()}, {"total", 0}, {"offset", offset}, {"items", json::array()}};
    if (catalog != nullptr && catalog->loaded()) {
        std::size_t total = 0;
        for (const gamedata::ItemDefinition* item :
             catalog->search(url_decode(arguments.text("q").value_or("")), offset, limit, &total)) {
            reply["items"].push_back({{"id", item->id},
                                      {"type", item->type},
                                      {"class", item->itemClass},
                                      {"tier", item->tier},
                                      {"maxStack", item->maxStack},
                                      {"minGearScore", item->minGearScore},
                                      {"maxGearScore", item->maxGearScore}});
        }
        reply["total"] = total;
    }
    return json_reply(200, reply.dump());
}

service::HttpResponse search_creatures(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    if (!caller(access, context, refusal)) {
        return refusal;
    }
    const commands::QueryArguments arguments(context.request);
    std::size_t limit = kSearchDefault;
    std::size_t offset = 0;
    if (arguments.text("limit")) {
        const auto value = arguments.integer("limit", 1, kSearchLimit);
        if (!value) {
            return message(400, "limit must be a number from 1 to 200");
        }
        limit = static_cast<std::size_t>(*value);
    }
    if (arguments.text("offset")) {
        const auto value = arguments.integer("offset", 0, 10000000);
        if (!value) {
            return message(400, "offset must be a number from 0 to 10000000");
        }
        offset = static_cast<std::size_t>(*value);
    }
    // The creature data does not change after the start of the backend: a read needs no world task.
    const gamedata::CreatureData* data = services.world.options().creatureData;
    const bool loaded = data != nullptr && data->loaded();
    json reply{{"loaded", loaded}, {"total", 0}, {"offset", offset}, {"kinds", json::array()}};
    if (loaded) {
        std::size_t total = 0;
        for (const gamedata::CreatureKind* kind :
             data->search(url_decode(arguments.text("q").value_or("")), offset, limit, &total)) {
            reply["kinds"].push_back(commands::creature_kind_json(*data, *kind));
        }
        reply["total"] = total;
    }
    return json_reply(200, reply.dump());
}

// Phase 11C: GET /admin/v1/characters/{character}/lore, the lore pages that a character read (read-only).
service::HttpResponse get_character_lore(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    if (!caller(access, context, refusal)) {
        return refusal;
    }
    const auto found = context.parameters.find("character");
    const std::string character = found != context.parameters.end() ? found->second : std::string();
    return in_world(services, [character](world::World& target) { return commands::lore_reply(target, character); });
}

service::HttpResponse list_places(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    if (!caller(access, context, refusal)) {
        return refusal;
    }
    // The travel places do not change after the start of the backend: a read needs no world task.
    return json_reply(200, commands::travel_places_json(services.world.options().travelPlaces).dump());
}

service::HttpResponse list_presets(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    if (!caller(access, context, refusal)) {
        return refusal;
    }
    // The presets are project data with the check of the start (a task of the world: the check can run at the first use).
    return in_world(services, [](world::World& target) { return json_reply(200, commands::presets_json(target).dump(-1, ' ', false, nlohmann::json::error_handler_t::replace)); });
}

service::HttpResponse list_backstories(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    if (!caller(access, context, refusal)) {
        return refusal;
    }
    // Stage 1.8a: the backstory templates of the quest data (decision D2 option C: the user selects one).
    return in_world(services, [](world::World& target) { return json_reply(200, commands::backstories_json(target).dump()); });
}

service::HttpResponse list_quest_support(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    if (!caller(access, context, refusal)) {
        return refusal;
    }
    // Stage 1.8e / Phase 21: computed off the world thread and cached so the 8 MB manifest never starves World::tick().
    return json_reply(200, commands::cached_quest_support_json_text(services.world));
}

service::HttpResponse list_encounters(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    if (!caller(access, context, refusal)) {
        return refusal;
    }
    // Stage QG5c2: the encounter recipes, taken or refused with their causes (a reader).
    return in_world(services, [](world::World& target) { return json_reply(200, commands::encounter_recipes(target).dump()); });
}

service::HttpResponse get_tuning(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    if (!caller(access, context, refusal)) {
        return refusal;
    }
    return in_world(services, [](world::World& target) {
        const json reply = {
            {"ok", true},
            {"tuning", world::solo_tuning_to_json(target.solo_tuning())},
            {"presets", world::solo_tuning_presets_json()},
            {"hooks", world::solo_tuning_hooks_json()},
        };
        return json_reply(200, reply.dump());
    });
}

service::HttpResponse set_tuning(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    if (!caller(access, context, refusal)) {
        return refusal;
    }
    const json body = json::parse(context.request.body, nullptr, false);
    if (body.is_discarded() || !body.is_object()) {
        return message(400, "body must be a JSON object");
    }
    return in_world(services, [body](world::World& target) {
        world::SoloTuning next = target.solo_tuning();
        std::string error;
        if (!world::apply_solo_tuning_patch(body, next, error)) {
            return message(400, error);
        }
        if (!target.set_solo_tuning(next, &error)) {
            return message(500, error.empty() ? "could not persist solo tuning" : error);
        }
        const json reply = {
            {"ok", true},
            {"tuning", world::solo_tuning_to_json(target.solo_tuning())},
            {"presets", world::solo_tuning_presets_json()},
            {"hooks", world::solo_tuning_hooks_json()},
        };
        return json_reply(200, reply.dump());
    });
}

service::HttpResponse exchange_catalog(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    if (!caller(access, context, refusal)) {
        return refusal;
    }
    const commands::QueryArguments query(context.request);
    const std::string category = url_decode(query.text("category").value_or(""));
    const std::string search = url_decode(query.text("q").value_or(""));
    const std::size_t limit = static_cast<std::size_t>(query.integer("limit", 1, kSearchLimit).value_or(100));
    const json reply = world::exchange_catalog_json(services.world.options().itemCatalog, category, search, limit);
    return json_reply(200, reply.dump());
}

service::HttpResponse exchange_buy(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    const auto steamId = caller(access, context, refusal);
    if (!steamId) {
        return refusal;
    }
    const json body = json::parse(context.request.body, nullptr, false);
    if (body.is_discarded() || !body.is_object()) {
        return message(400, "body must be a JSON object");
    }
    if (!body.contains("itemId") || !body["itemId"].is_string() || body["itemId"].get<std::string>().empty()) {
        return message(400, "give itemId (string)");
    }
    std::uint64_t quantity = 1;
    if (body.contains("quantity")) {
        if (!body["quantity"].is_number_integer()) {
            return message(400, "quantity must be a positive integer");
        }
        const std::int64_t rawQty = body["quantity"].get<std::int64_t>();
        if (rawQty < 1 || rawQty > static_cast<std::int64_t>(world::kGiveLimit)) {
            return message(400, "quantity must be between 1 and 100000");
        }
        quantity = static_cast<std::uint64_t>(rawQty);
    }
    const std::string itemId = body["itemId"].get<std::string>();
    const std::string wantedChar =
        body.contains("character") && body["character"].is_string() ? body["character"].get<std::string>() : std::string{};

    return in_world(services, [steamId = *steamId, itemId, quantity, wantedChar](world::World& target) {
        const auto account = target.store().find_account_of_steam_id(steamId);
        if (!account) {
            return message(404, kNoCharacter);
        }
        std::string selected;
        int best = 0;
        for (const state::Character& ch : target.store().list_characters(account->personaId)) {
            const world::Entity* entity = target.find_character(ch.characterId);
            const int score = entity == nullptr ? 1 : entity->owner != 0 ? 3 : 2;
            if (wantedChar.empty() ? score > best : ch.characterId == wantedChar) {
                selected = ch.characterId;
                best = score;
            }
        }
        if (selected.empty()) {
            return message(404, kNoCharacter);
        }
        const auto entry = world::exchange_lookup(target.options().itemCatalog, itemId);
        if (!entry) {
            return message(400, "unknown item '" + itemId + "' in loaded item catalog");
        }
        if (entry->unitPriceCents > 0 && quantity > world::kWalletLimit / entry->unitPriceCents + 1) {
            return message(400, "insufficient coin for requested quantity");
        }
        const std::uint64_t totalCost = entry->unitPriceCents * quantity;
        std::uint64_t newCoin = 0;
        std::uint32_t ownedCount = 0;
        const world::ItemResult res = target.inventory().buy_item(
            selected, entry->itemId, static_cast<std::uint32_t>(quantity), totalCost, &newCoin, &ownedCount);
        if (!res.ok()) {
            const int status = res.error == world::ItemError::storeFailed ? 500 : 400;
            return message(status, world::item_error_text(res.error));
        }
        const json reply = {
            {"ok", true},
            {"character", selected},
            {"itemId", entry->itemId},
            {"name", entry->name},
            {"quantity", quantity},
            {"unitPriceCents", entry->unitPriceCents},
            {"totalCostCents", totalCost},
            {"coinCents", newCoin},
            {"coin", static_cast<double>(newCoin) / 100.0},
            {"itemCount", ownedCount},
        };
        return json_reply(200, reply.dump());
    });
}


service::HttpResponse get_housing(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    const auto steamId = caller(access, context, refusal);
    if (!steamId) {
        return refusal;
    }
    const commands::QueryArguments query(context.request);
    const std::string wantedChar = query.text("character").value_or("");
    const std::uint32_t filterTerritory = static_cast<std::uint32_t>(query.number("territoryId", 0.0F, 9999.0F).value_or(0.0F));
    const std::string filterSettlement = query.text("settlement").value_or("");
    return in_world(services, [steamId = *steamId, wantedChar, filterTerritory, filterSettlement](world::World& target) {
        const auto account = target.store().find_account_of_steam_id(steamId);
        if (!account) {
            return message(404, kNoCharacter);
        }
        std::string selected;
        int best = 0;
        for (const state::Character& ch : target.store().list_characters(account->personaId)) {
            const world::Entity* entity = target.find_character(ch.characterId);
            const int score = entity == nullptr ? 1 : entity->owner != 0 ? 3 : 2;
            if (wantedChar.empty() ? score > best : ch.characterId == wantedChar) {
                selected = ch.characterId;
                best = score;
            }
        }
        if (selected.empty()) {
            return message(404, kNoCharacter);
        }
        const world::Entity* entity = target.find_character(selected);
        const std::vector<state::HouseRow> houses = entity != nullptr ? entity->houses : target.store().list_houses(selected);
        const std::vector<state::HouseItemRow> items =
            entity != nullptr ? entity->houseItems : target.store().list_all_house_items(selected);

        json housesJson = json::array();
        for (const state::HouseRow& h : houses) {
            json placed = json::array();
            std::size_t trophyCount = 0;
            for (const state::HouseItemRow& it : items) {
                if (it.houseId != h.houseId) {
                    continue;
                }
                if (it.isTrophy) {
                    ++trophyCount;
                }
                placed.push_back({
                    {"instanceId", it.instanceId},
                    {"itemId", it.itemId},
                    {"position", {it.posX, it.posY, it.posZ}},
                    {"rotation", {it.rotX, it.rotY, it.rotZ, it.rotW}},
                    {"isTrophy", it.isTrophy},
                    {"trophyGroup", it.trophyGroup},
                    {"trophyBuffId", it.trophyBuffId},
                });
            }
            std::uint32_t maxItems = 100;
            std::uint32_t maxTrophies = 5;
            if (const auto* hd = target.housing().data(); hd != nullptr && hd->loaded()) {
                if (const auto* tr = hd->find_type(h.tier)) {
                    maxItems = tr->maxItems;
                    maxTrophies = tr->maxTrophies;
                }
            }
            housesJson.push_back({
                {"houseId", h.houseId},
                {"plotId", h.plotId},
                {"territoryId", h.territoryId},
                {"territoryName", h.territoryName},
                {"tier", h.tier},
                {"position", {h.position.x, h.position.y, h.position.z}},
                {"upkeepActive", target.housing().upkeep_active(h)},
                {"upkeepPaidUntilNs", h.upkeepPaidUntilNs},
                {"recallCooldownUntilNs", h.recallCooldownUntilNs},
                {"itemCount", placed.size()},
                {"maxItems", maxItems},
                {"trophyCount", trophyCount},
                {"maxTrophies", maxTrophies},
                {"items", placed},
            });
        }
        json plotsJson = json::array();
        std::size_t totalPlots = 0;
        if (const auto* hd = target.housing().data(); hd != nullptr && hd->loaded()) {
            totalPlots = hd->plots().size();
            std::string lowSettlement = filterSettlement;
            std::transform(lowSettlement.begin(), lowSettlement.end(), lowSettlement.begin(),
                           [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
            for (const gamedata::HousePlotRow& p : hd->plots()) {
                if (filterTerritory != 0 && p.territoryId != filterTerritory) {
                    continue;
                }
                if (!lowSettlement.empty()) {
                    std::string ps = p.settlement;
                    std::transform(ps.begin(), ps.end(), ps.begin(),
                                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
                    if (ps.find(lowSettlement) == std::string::npos) {
                        continue;
                    }
                }
                plotsJson.push_back({
                    {"plotId", std::to_string(p.plotId)},
                    {"address", p.address},
                    {"settlement", p.settlement},
                    {"territoryId", p.territoryId},
                    {"houseTypeId", p.houseTypeId},
                    {"tier", p.tier},
                    {"position", {p.posX, p.posY, p.posZ}},
                    {"yaw", p.yaw},
                    {"slice", p.slice},
                });
            }
        }
        json reply = {
            {"character", selected},
            {"houseCount", houses.size()},
            {"maxHouses", world::Housing::kMaxHousesPerCharacter},
            {"activeTrophyBuffs", entity != nullptr ? json(entity->activeTrophyBuffs) : json::array()},
            {"houses", housesJson},
            {"plotCount", totalPlots},
            {"plots", plotsJson},
        };
        return json_reply(200, reply.dump());
    });
}

bool parse_json_object(const std::string& raw, bool allowEmpty, json& out, std::string& err) {
    if (raw.empty()) {
        if (allowEmpty) {
            out = json::object();
            return true;
        }
        err = "invalid JSON body";
        return false;
    }
    out = json::parse(raw, nullptr, false);
    if (out.is_discarded() || !out.is_object()) {
        err = "invalid JSON body (expected object)";
        return false;
    }
    return true;
}

bool read_string(const json& obj, const char* key, std::string& out, const std::string& def, std::string& err) {
    if (!obj.contains(key)) {
        out = def;
        return true;
    }
    if (!obj[key].is_string()) {
        err = std::string("field '") + key + "' must be a string";
        return false;
    }
    out = obj[key].get<std::string>();
    return true;
}

bool read_bool(const json& obj, const char* key, bool& out, bool def, std::string& err) {
    if (!obj.contains(key)) {
        out = def;
        return true;
    }
    if (!obj[key].is_boolean()) {
        err = std::string("field '") + key + "' must be a boolean";
        return false;
    }
    out = obj[key].get<bool>();
    return true;
}

bool read_u64(const json& obj, const char* key, std::uint64_t& out, std::uint64_t def, std::string& err) {
    if (!obj.contains(key)) {
        out = def;
        return true;
    }
    const json& v = obj[key];
    if (v.is_number_unsigned()) {
        out = v.get<std::uint64_t>();
        return true;
    }
    if (v.is_number_integer()) {
        const std::int64_t s = v.get<std::int64_t>();
        if (s >= 0) {
            out = static_cast<std::uint64_t>(s);
            return true;
        }
    }
    err = std::string("field '") + key + "' must be a non-negative integer";
    return false;
}

bool read_u32(const json& obj, const char* key, std::uint32_t& out, std::uint32_t def, std::string& err) {
    std::uint64_t tmp = def;
    if (!read_u64(obj, key, tmp, def, err)) {
        return false;
    }
    if (tmp > static_cast<std::uint64_t>(std::numeric_limits<std::uint32_t>::max())) {
        err = std::string("field '") + key + "' is out of range";
        return false;
    }
    out = static_cast<std::uint32_t>(tmp);
    return true;
}

bool read_u16(const json& obj, const char* key, std::uint16_t& out, std::uint16_t def, std::string& err) {
    std::uint64_t tmp = def;
    if (!read_u64(obj, key, tmp, def, err)) {
        return false;
    }
    if (tmp > static_cast<std::uint64_t>(std::numeric_limits<std::uint16_t>::max())) {
        err = std::string("field '") + key + "' is out of range";
        return false;
    }
    out = static_cast<std::uint16_t>(tmp);
    return true;
}

bool read_float(const json& obj, const char* key, float& out, float def, std::string& err) {
    if (!obj.contains(key)) {
        out = def;
        return true;
    }
    const json& v = obj[key];
    if (!v.is_number() || v.is_boolean()) {
        err = std::string("field '") + key + "' must be a number";
        return false;
    }
    out = v.get<float>();
    return true;
}

service::HttpResponse post_housing(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    const auto steamId = caller(access, context, refusal);
    if (!steamId) {
        return refusal;
    }
    json body;
    std::string parseErr;
    if (!parse_json_object(context.request.body, false, body, parseErr)) {
        return message(400, parseErr);
    }
    std::string action;
    std::string wantedChar;
    if (!read_string(body, "action", action, "", parseErr) || action.empty()) {
        return message(400, parseErr.empty() ? "missing string field 'action'" : parseErr);
    }
    if (!read_string(body, "character", wantedChar, "", parseErr)) {
        return message(400, parseErr);
    }
    std::uint64_t houseId = 0;
    if (!read_u64(body, "houseId", houseId, 0ULL, parseErr)) {
        return message(400, parseErr);
    }
    std::string plotId;
    if (!read_string(body, "plotId", plotId, "", parseErr)) {
        return message(400, parseErr);
    }
    std::uint32_t territoryId = 0;
    std::string territoryName;
    std::uint32_t tier = 1;
    std::optional<state::WorldPosition> customPos;
    std::string itemId;
    float px = 0.0F, py = 0.0F, pz = 0.0F, rx = 0.0F, ry = 0.0F, rz = 0.0F, rw = 1.0F;
    std::uint64_t instanceId = 0;
    if (action == "buy") {
        if (!read_u32(body, "territoryId", territoryId, 0U, parseErr) ||
            !read_string(body, "territoryName", territoryName, "", parseErr) ||
            !read_u32(body, "tier", tier, 1U, parseErr)) {
            return message(400, parseErr);
        }
        if (body.contains("position")) {
            if (!body["position"].is_array() || body["position"].size() != 3 ||
                !body["position"][0].is_number() || !body["position"][1].is_number() || !body["position"][2].is_number()) {
                return message(400, "field 'position' must be an array of 3 numbers");
            }
            state::WorldPosition pos{};
            pos.x = body["position"][0].get<float>();
            pos.y = body["position"][1].get<float>();
            pos.z = body["position"][2].get<float>();
            customPos = pos;
        }
    } else if (action == "place_item") {
        if (!read_string(body, "itemId", itemId, "", parseErr) ||
            !read_float(body, "x", px, 0.0F, parseErr) ||
            !read_float(body, "y", py, 0.0F, parseErr) ||
            !read_float(body, "z", pz, 0.0F, parseErr) ||
            !read_float(body, "rx", rx, 0.0F, parseErr) ||
            !read_float(body, "ry", ry, 0.0F, parseErr) ||
            !read_float(body, "rz", rz, 0.0F, parseErr) ||
            !read_float(body, "rw", rw, 1.0F, parseErr)) {
            return message(400, parseErr);
        }
    } else if (action == "remove_item") {
        if (!read_u64(body, "instanceId", instanceId, 0ULL, parseErr)) {
            return message(400, parseErr);
        }
    }
    return in_world(services, [steamId = *steamId, action, wantedChar, houseId, plotId, territoryId, territoryName, tier, customPos, itemId, px, py, pz, rx, ry, rz, rw, instanceId](world::World& target) {
        const auto account = target.store().find_account_of_steam_id(steamId);
        if (!account) {
            return message(404, kNoCharacter);
        }
        std::string selected;
        int best = 0;
        for (const state::Character& ch : target.store().list_characters(account->personaId)) {
            const world::Entity* entity = target.find_character(ch.characterId);
            const int score = entity == nullptr ? 1 : entity->owner != 0 ? 3 : 2;
            if (wantedChar.empty() ? score > best : ch.characterId == wantedChar) {
                selected = ch.characterId;
                best = score;
            }
        }
        if (selected.empty()) {
            return message(404, kNoCharacter);
        }
        world::Entity* entity = target.find_character(selected);
        if (entity == nullptr) {
            return message(400, "character must be in world for housing actions");
        }
        if (action == "buy") {
            const state::WorldPosition pos = customPos.value_or(entity->position);
            const auto res = target.housing().buy_house(*entity, plotId, territoryId, territoryName, tier, pos);
            if (!res.ok()) {
                return message(400, world::housing_error_text(res.error));
            }
            return json_reply(200, json{{"ok", true}, {"houseId", res.house.houseId}, {"plotId", res.house.plotId},
                                        {"territoryId", res.house.territoryId}, {"territoryName", res.house.territoryName},
                                        {"tier", res.house.tier}, {"position", {res.house.position.x, res.house.position.y, res.house.position.z}},
                                        {"coinSpent", res.coinSpent}}.dump());
        }
        if (action == "pay_upkeep") {
            const auto res = target.housing().pay_upkeep(*entity, houseId);
            if (!res.ok()) {
                return message(400, world::housing_error_text(res.error));
            }
            return json_reply(200, json{{"ok", true}, {"houseId", res.houseId}, {"coinSpent", res.coinSpent}}.dump());
        }
        auto resolve_house_id = [&]() -> std::uint64_t {
            if (houseId != 0) {
                return houseId;
            }
            const std::string& plotKey = plotId;
            if (!plotKey.empty()) {
                if (const state::HouseRow* byPlot = target.housing().resolve_house_by_plot(*entity, plotKey)) {
                    return byPlot->houseId;
                }
            }
            return 0;
        };
        if (action == "enter") {
            const std::uint64_t targetHouseId = resolve_house_id();
            const auto err = target.housing().enter_house(*entity, targetHouseId);
            if (err != world::HousingError::none) {
                return message(400, world::housing_error_text(err));
            }
            return json_reply(200, json{{"ok", true}, {"houseId", entity->enteredHouseId}}.dump());
        }
        if (action == "recall") {
            const std::uint64_t targetHouseId = resolve_house_id();
            const auto res = target.housing().recall_to_house(*entity, targetHouseId);
            if (!res.ok()) {
                return message(400, world::housing_error_text(res.error));
            }
            return json_reply(200, json{{"ok", true}, {"houseId", res.houseId}, {"freeSoloRecall", res.freeSoloRecall}}.dump());
        }
        if (action == "reset_cooldown") {
            const auto err = target.housing().reset_recall_cooldown(*entity, houseId);
            if (err != world::HousingError::none) {
                return message(400, world::housing_error_text(err));
            }
            return json_reply(200, json{{"ok", true}}.dump());
        }
        if (action == "place_item") {
            const auto res = target.housing().place_item(*entity, houseId, itemId, px, py, pz, rx, ry, rz, rw);
            if (!res.ok()) {
                return message(400, world::housing_error_text(res.error));
            }
            return json_reply(200, json{{"ok", true}, {"instanceId", res.item.instanceId},
                                        {"activeTrophyBuffCount", res.activeTrophyBuffCount}}.dump());
        }
        if (action == "remove_item") {
            const auto res = target.housing().remove_item(*entity, houseId, instanceId);
            if (!res.ok()) {
                return message(400, world::housing_error_text(res.error));
            }
            return json_reply(200, json{{"ok", true}, {"activeTrophyBuffCount", res.activeTrophyBuffCount}}.dump());
        }
        if (action == "abandon") {
            const auto err = target.housing().abandon_house(*entity, houseId);
            if (err != world::HousingError::none) {
                return message(400, world::housing_error_text(err));
            }
            return json_reply(200, json{{"ok", true}}.dump());
        }
        return message(400, "unknown housing action '" + action + "'");
    });
}



// Stage B (Aeternum parity): the rested experience pool and the collected transmog appearances of a character.
std::optional<std::string> stage_b_character(world::World& target, const std::string& wanted) {
    if (wanted.empty() || !target.store().find_character(wanted)) {
        return std::nullopt;
    }
    return wanted;
}

json rested_json(world::World& target, const std::string& characterId) {
    const state::RestedRow row = target.store().rested(characterId);
    const std::uint32_t level = target.progress().view(characterId).value_or(world::ProgressView{}).progression.level;
    const std::uint64_t levelXp = target.progress().level_experience(level);
    const world::Entity* entity = target.find_character(characterId);
    return json{
        {"characterId", characterId},
        {"restedXp", target.progress().rested_experience(characterId)},
        {"level", level},
        {"levelExperience", levelXp},
        {"restedCap", levelXp * 3 / 2},
        {"lastLogoutAt", row.lastLogoutAt},
        {"lastLogoutInSanctuary", row.lastLogoutInSanctuary},
        {"inWorld", entity != nullptr},
        {"inSettlementNow", entity != nullptr ? json(target.in_settlement(*entity)) : json(nullptr)},
        {"restedXpEnabled", target.solo_tuning().restedXpEnabled},
        {"restedXpAccrualMultiplier", target.solo_tuning().restedXpAccrualMultiplier},
        {"schemaVersion", target.store().schema_version()},
    };
}

service::HttpResponse get_rested(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    const auto steamId = caller(access, context, refusal);
    if (!steamId) {
        return refusal;
    }
    const commands::QueryArguments query(context.request);
    const std::string wanted = query.text("characterId").value_or(query.text("character").value_or(""));
    return in_world(services, [wanted](world::World& target) -> service::HttpResponse {
        const auto characterId = stage_b_character(target, wanted);
        if (!characterId) {
            return message(wanted.empty() ? 400 : 404, wanted.empty() ? "give characterId=ID" : kNoCharacter);
        }
        return json_reply(200, rested_json(target, *characterId).dump());
    });
}

service::HttpResponse post_rested(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    const auto steamId = caller(access, context, refusal);
    if (!steamId) {
        return refusal;
    }
    json body;
    std::string parseErr;
    if (!parse_json_object(context.request.body, false, body, parseErr)) {
        return message(400, parseErr);
    }
    std::string wanted;
    if (body.contains("characterId") && body["characterId"].is_string()) {
        wanted = body["characterId"].get<std::string>();
    } else if (body.contains("character") && body["character"].is_string()) {
        wanted = body["character"].get<std::string>();
    }
    const bool hasSet = body.contains("restedXp");
    const bool hasAdd = body.contains("addRestedXp");
    if (hasSet == hasAdd) {
        return message(400, "give exactly one of restedXp or addRestedXp");
    }
    const json& value = hasSet ? body["restedXp"] : body["addRestedXp"];
    if (!value.is_number_integer() || value.get<std::int64_t>() < 0 || value.get<std::int64_t>() > 4000000000LL) {
        return message(400, "restedXp and addRestedXp must be whole numbers from 0 to 4000000000");
    }
    const std::uint64_t amount = static_cast<std::uint64_t>(value.get<std::int64_t>());
    return in_world(services, [wanted, hasSet, amount](world::World& target) -> service::HttpResponse {
        const auto characterId = stage_b_character(target, wanted);
        if (!characterId) {
            return message(wanted.empty() ? 400 : 404, wanted.empty() ? "give characterId" : kNoCharacter);
        }
        const std::uint64_t next = hasSet ? amount : target.progress().rested_experience(*characterId) + amount;
        if (!target.progress().set_rested_experience(*characterId, next)) {
            return message(500, "the database did not accept the rested experience");
        }
        return json_reply(200, rested_json(target, *characterId).dump());
    });
}

json transmog_json(world::World& target, const std::string& characterId) {
    json unlocks = json::array();
    for (const state::TransmogUnlockRow& row : target.store().list_transmog_unlocks(characterId)) {
        unlocks.push_back({{"appearanceCrc", row.appearanceCrc}, {"itemId", row.itemId}, {"unlockedAt", row.unlockedAt}});
    }
    return json{
        {"characterId", characterId},
        {"unlockCount", unlocks.size()},
        {"unlocks", std::move(unlocks)},
        {"unlockAllStoreCosmetics", target.solo_tuning().unlockAllStoreCosmetics},
        {"schemaVersion", target.store().schema_version()},
    };
}

service::HttpResponse get_transmog(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    const auto steamId = caller(access, context, refusal);
    if (!steamId) {
        return refusal;
    }
    const commands::QueryArguments query(context.request);
    const std::string wanted = query.text("characterId").value_or(query.text("character").value_or(""));
    return in_world(services, [wanted](world::World& target) -> service::HttpResponse {
        const auto characterId = stage_b_character(target, wanted);
        if (!characterId) {
            return message(wanted.empty() ? 400 : 404, wanted.empty() ? "give characterId=ID" : kNoCharacter);
        }
        // The gear that the character has counts as collected (covers items stored before this stage).
        (void)target.inventory().record_transmog_unlocks_of_holdings(*characterId);
        return json_reply(200, transmog_json(target, *characterId).dump());
    });
}

service::HttpResponse post_transmog(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    const auto steamId = caller(access, context, refusal);
    if (!steamId) {
        return refusal;
    }
    json body;
    std::string parseErr;
    if (!parse_json_object(context.request.body, false, body, parseErr)) {
        return message(400, parseErr);
    }
    std::string wanted;
    if (body.contains("characterId") && body["characterId"].is_string()) {
        wanted = body["characterId"].get<std::string>();
    }
    std::string action = body.contains("action") && body["action"].is_string() ? body["action"].get<std::string>() : "unlock";
    std::vector<std::string> itemIds;
    if (body.contains("itemId") && body["itemId"].is_string()) {
        itemIds.push_back(body["itemId"].get<std::string>());
    }
    if (body.contains("itemIds") && body["itemIds"].is_array()) {
        for (const json& id : body["itemIds"]) {
            if (id.is_string()) {
                itemIds.push_back(id.get<std::string>());
            }
        }
    }
    if (action != "unlock" && action != "clear" && action != "sync") {
        return message(400, "action must be unlock, sync, or clear");
    }
    return in_world(services, [wanted, action, itemIds](world::World& target) -> service::HttpResponse {
        const auto characterId = stage_b_character(target, wanted);
        if (!characterId) {
            return message(wanted.empty() ? 400 : 404, wanted.empty() ? "give characterId" : kNoCharacter);
        }
        if (action == "clear") {
            if (!target.store().clear_transmog_unlocks(*characterId)) {
                return message(500, "the database did not accept the change");
            }
        } else if (action == "sync") {
            (void)target.inventory().record_transmog_unlocks_of_holdings(*characterId);
        } else {
            if (itemIds.empty()) {
                return message(400, "give itemId or itemIds");
            }
            (void)target.inventory().record_transmog_unlocks(*characterId, itemIds);
        }
        return json_reply(200, transmog_json(target, *characterId).dump());
    });
}

json mounts_json(world::World& target, const std::string& characterId) {
    const world::MountStatusSnapshot snap = target.mounts().status(characterId);
    json unlocked = json::array();
    for (const state::MountUnlockRow& row : snap.unlockedMounts) {
        unlocked.push_back({
            {"mountId", row.mountId},
            {"mountName", row.mountName},
            {"mountType", row.mountType},
            {"unlockedAt", row.unlockedAt},
        });
    }
    return json{
        {"characterId", snap.characterId},
        {"unlockedMounts", std::move(unlocked)},
        {"activeMountId", snap.activeMountId},
        {"mounted", snap.mounted},
        {"sprinting", snap.sprinting},
        {"inCombat", snap.inCombat},
        {"ridingRank", snap.ridingRank},
        {"ridingPoints", snap.ridingPoints},
        {"ridingCap", snap.ridingCap},
        {"ridingSpeedBonus", snap.ridingSpeedBonus},
        {"moveMultiplier", snap.moveMultiplier},
        {"sprintMultiplier", snap.sprintMultiplier},
        {"dailyFeeds", snap.dailyFeeds},
        {"dailyFeedCap", snap.dailyFeedCap},
        {"feedDay", snap.feedDay},
    };
}

service::HttpResponse get_mounts(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    const auto steamId = caller(access, context, refusal);
    if (!steamId) {
        return refusal;
    }
    const commands::QueryArguments query(context.request);
    const std::string wanted = query.text("characterId").value_or(query.text("character").value_or(""));
    return in_world(services, [wanted](world::World& target) -> service::HttpResponse {
        const auto characterId = stage_b_character(target, wanted);
        if (!characterId) {
            return message(wanted.empty() ? 400 : 404, wanted.empty() ? "give characterId=ID" : kNoCharacter);
        }
        return json_reply(200, mounts_json(target, *characterId).dump());
    });
}

service::HttpResponse get_breaches(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    if (!caller(access, context, refusal)) {
        return refusal;
    }
    return in_world(services, [](world::World& target) -> service::HttpResponse {
        return json_reply(200, target.breaches().snapshot_json().dump());
    });
}

service::HttpResponse post_breaches(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    if (!caller(access, context, refusal)) {
        return refusal;
    }
    nlohmann::json body;
    try {
        body = context.request.body.empty() ? nlohmann::json::object() : nlohmann::json::parse(context.request.body);
    } catch (const std::exception&) {
        return json_reply(400, nlohmann::json{{"error", "invalid JSON body"}}.dump());
    }
    if (!body.is_object()) {
        return json_reply(400, nlohmann::json{{"error", "body must be a JSON object"}}.dump());
    }
    const std::string action = body.value("action", std::string{});
    return in_world(services, [action, body](world::World& target) -> service::HttpResponse {
        if (action == "spawn") {
            const std::uint16_t tid = static_cast<std::uint16_t>(body.value("territoryId", 0));
            std::optional<world::BreachTier> tier;
            if (body.contains("tier") && body["tier"].is_string()) {
                const std::string t = body["tier"].get<std::string>();
                if (t == "major") tier = world::BreachTier::major;
                else if (t == "minor") tier = world::BreachTier::minor;
                else return json_reply(400, nlohmann::json{{"error", "tier must be minor or major"}}.dump());
            }
            const auto id = target.breaches().spawn_breach(tid, tier);
            if (!id) {
                return json_reply(409, nlohmann::json{{"error", "could not spawn breach (creature data unavailable)"}}.dump());
            }
            nlohmann::json out = target.breaches().snapshot_json();
            out["spawnedId"] = *id;
            return json_reply(200, out.dump());
        }
        if (action == "rotate") {
            const std::size_t spawned = target.breaches().rotate_now();
            nlohmann::json out = target.breaches().snapshot_json();
            out["rotatedSpawned"] = spawned;
            return json_reply(200, out.dump());
        }
        if (action == "clear") {
            const std::size_t cleared = target.breaches().clear_all();
            nlohmann::json out = target.breaches().snapshot_json();
            out["cleared"] = cleared;
            return json_reply(200, out.dump());
        }
        return json_reply(400, nlohmann::json{{"error", "action must be spawn, rotate, or clear"}}.dump());
    });
}


// Phase 21L: Client 22469132 stats-service.amazongames.com leaderboards HTTPS endpoint.
service::HttpResponse stats_service_leaderboards(const Services& services, const RouteContext& context) {
    const commands::QueryArguments query(context.request);
    const std::string category = url_decode(query.text("category").value_or(""));
    const std::string characterId = url_decode(query.text("characterId").value_or(""));
    return in_world(services, [category, characterId](world::World& target) -> service::HttpResponse {
        return json_reply(200, target.leaderboards().snapshot_json(category, characterId).dump());
    });
}

service::HttpResponse get_leaderboards(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    if (!caller(access, context, refusal)) {
        return refusal;
    }
    const commands::QueryArguments query(context.request);
    const std::string category = url_decode(query.text("category").value_or(""));
    const std::string characterId = url_decode(query.text("characterId").value_or(""));
    return in_world(services, [category, characterId](world::World& target) -> service::HttpResponse {
        return json_reply(200, target.leaderboards().snapshot_json(category, characterId).dump());
    });
}

service::HttpResponse post_leaderboards(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    if (!caller(access, context, refusal)) {
        return refusal;
    }
    nlohmann::json body;
    try {
        body = context.request.body.empty() ? nlohmann::json::object() : nlohmann::json::parse(context.request.body);
    } catch (const std::exception&) {
        return json_reply(400, nlohmann::json{{"error", "invalid JSON body"}}.dump());
    }
    if (!body.is_object()) {
        return json_reply(400, nlohmann::json{{"error", "body must be a JSON object"}}.dump());
    }
    const std::string action = body.value("action", std::string{});
    const std::string characterId = body.value("characterId", std::string{});
    const std::string category = body.value("category", std::string{});
    return in_world(services, [action, characterId, category, body](world::World& target) -> service::HttpResponse {
        if (action == "record") {
            const std::uint64_t delta = body.value("delta", std::uint64_t{1});
            const std::string characterName = body.value("characterName", std::string{});
            const auto res = target.leaderboards().record(characterId, category, delta, characterName);
            nlohmann::json out = target.leaderboards().snapshot_json(category, characterId);
            out["ok"] = res.ok;
            out["error"] = res.error;
            out["scoreAfter"] = res.scoreAfter;
            return json_reply(res.ok ? 200 : 400, out.dump());
        }
        if (action == "claim_reward") {
            const std::string tier = body.value("tier", std::string{});
            const auto res = target.leaderboards().claim_reward(characterId, category, tier);
            nlohmann::json out = target.leaderboards().snapshot_json(category, characterId);
            out["ok"] = res.ok;
            out["error"] = res.error;
            out["coinAwarded"] = res.coinAwarded;
            out["seasonXpAwarded"] = res.seasonXpAwarded;
            return json_reply(res.ok ? 200 : 400, out.dump());
        }
        if (action == "rotate") {
            const auto res = target.leaderboards().rotate();
            nlohmann::json out = target.leaderboards().snapshot_json();
            out["ok"] = res.ok;
            out["rotationId"] = res.rotationId;
            return json_reply(res.ok ? 200 : 400, out.dump());
        }
        return json_reply(400, nlohmann::json{{"error", "unknown action"}}.dump());
    });
}

service::HttpResponse get_music(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    if (!caller(access, context, refusal)) {
        return refusal;
    }
    const commands::QueryArguments query(context.request);
    const std::string characterId = url_decode(query.text("characterId").value_or(""));
    return in_world(services, [characterId](world::World& target) -> service::HttpResponse {
        return json_reply(200, target.music().snapshot_json(characterId).dump());
    });
}

service::HttpResponse post_music(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    if (!caller(access, context, refusal)) {
        return refusal;
    }
    nlohmann::json body;
    try {
        body = context.request.body.empty() ? nlohmann::json::object() : nlohmann::json::parse(context.request.body);
    } catch (const std::exception&) {
        return json_reply(400, nlohmann::json{{"error", "invalid JSON body"}}.dump());
    }
    if (!body.is_object()) {
        return json_reply(400, nlohmann::json{{"error", "body must be a JSON object"}}.dump());
    }
    const std::string action = body.value("action", std::string{});
    const std::string characterId = body.value("characterId", std::string{});
    if (characterId.empty()) {
        return json_reply(400, nlohmann::json{{"error", "characterId is required"}}.dump());
    }
    return in_world(services, [action, characterId, body](world::World& target) -> service::HttpResponse {
        if (action == "perform") {
            const std::string songId = body.value("songId", std::string{"windwards_calling"});
            const std::string instrument = body.value("instrument", std::string{"flute"});
            const std::string difficulty = body.value("difficulty", std::string{"skilled"});
            const std::string buffKey = body.value("buffKey", std::string{"territory_standing"});
            const std::uint32_t rating = body.value("rating", 4U);
            const auto res = target.music().perform(characterId, songId, instrument, difficulty, buffKey, rating);
            nlohmann::json out = target.music().snapshot_json(characterId);
            out["ok"] = res.ok;
            out["error"] = res.error;
            out["statusId"] = res.statusId;
            out["statusAppliedLive"] = res.statusAppliedLive;
            out["musicianXpAwarded"] = res.musicianXpAwarded;
            out["musicianRank"] = res.musicianRank;
            out["seasonXpAwarded"] = res.seasonXpAwarded;
            return json_reply(res.ok ? 200 : 400, out.dump());
        }
        if (action == "unlock_song") {
            const std::string songId = body.value("songId", std::string{});
            const auto res = target.music().unlock_song(characterId, songId);
            nlohmann::json out = target.music().snapshot_json(characterId);
            out["ok"] = res.ok;
            out["error"] = res.error;
            return json_reply(res.ok ? 200 : 400, out.dump());
        }
        if (action == "clear_buff") {
            const auto res = target.music().clear_buff(characterId);
            nlohmann::json out = target.music().snapshot_json(characterId);
            out["ok"] = res.ok;
            out["error"] = res.error;
            return json_reply(res.ok ? 200 : 400, out.dump());
        }
        if (action == "emote") {
            const std::string emote = body.value("emote", std::string{"dance"});
            const auto res = target.music().perform_emote(characterId, emote);
            nlohmann::json out = target.music().snapshot_json(characterId);
            out["ok"] = res.ok;
            out["error"] = res.error;
            out["emote"] = emote;
            return json_reply(res.ok ? 200 : 400, out.dump());
        }
        return json_reply(400, nlohmann::json{{"error", "unknown action"}}.dump());
    });
}

service::HttpResponse get_mail(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    if (!caller(access, context, refusal)) {
        return refusal;
    }
    const commands::QueryArguments query(context.request);
    const std::string characterId = url_decode(query.text("characterId").value_or(""));
    return in_world(services, [characterId](world::World& target) -> service::HttpResponse {
        return json_reply(200, target.mail().snapshot_json(characterId).dump());
    });
}

service::HttpResponse post_mail(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    if (!caller(access, context, refusal)) {
        return refusal;
    }
    nlohmann::json body;
    try {
        body = context.request.body.empty() ? nlohmann::json::object() : nlohmann::json::parse(context.request.body);
    } catch (const std::exception&) {
        return json_reply(400, nlohmann::json{{"error", "invalid JSON body"}}.dump());
    }
    if (!body.is_object()) {
        return json_reply(400, nlohmann::json{{"error", "body must be a JSON object"}}.dump());
    }
    const std::string action = body.value("action", std::string{});
    return in_world(services, [action, body](world::World& target) -> service::HttpResponse {
        if (action == "send_system") {
            const std::string recipientId = body.value("recipientId", std::string{});
            const std::string senderName = body.value("senderName", std::string{"Soulwarden Post"});
            const std::string subject = body.value("subject", std::string{});
            const std::string msgBody = body.value("body", std::string{});
            const std::uint64_t coinCents = body.value("coinCents", std::uint64_t{0});
            const std::string itemId = body.value("itemId", std::string{});
            const std::uint32_t itemQuantity = body.value("itemQuantity", 0U);
            std::optional<std::uint32_t> gs;
            if (body.contains("itemGearScore") && body["itemGearScore"].is_number_unsigned()) {
                gs = body["itemGearScore"].get<std::uint32_t>();
            }
            const auto res =
                target.mail().send_system(recipientId, senderName, subject, msgBody, coinCents, itemId, itemQuantity, gs);
            nlohmann::json out = target.mail().snapshot_json(recipientId);
            out["ok"] = res.ok;
            out["error"] = res.error;
            out["mailId"] = res.mailId;
            return json_reply(res.ok ? 200 : 400, out.dump());
        }
        if (action == "send") {
            const std::string senderId = body.value("senderId", std::string{});
            const std::string recipientId = body.value("recipientId", std::string{});
            const std::string subject = body.value("subject", std::string{});
            const std::string msgBody = body.value("body", std::string{});
            const std::uint64_t coinCents = body.value("coinCents", std::uint64_t{0});
            const std::string itemId = body.value("itemId", std::string{});
            const std::uint32_t itemQuantity = body.value("itemQuantity", 0U);
            std::optional<std::uint32_t> gs;
            if (body.contains("itemGearScore") && body["itemGearScore"].is_number_unsigned()) {
                gs = body["itemGearScore"].get<std::uint32_t>();
            }
            const auto res =
                target.mail().send_player(senderId, recipientId, subject, msgBody, coinCents, itemId, itemQuantity, gs);
            nlohmann::json out = target.mail().snapshot_json(recipientId);
            out["ok"] = res.ok;
            out["error"] = res.error;
            out["mailId"] = res.mailId;
            return json_reply(res.ok ? 200 : 400, out.dump());
        }
        const std::string characterId = body.value("characterId", std::string{});
        const std::uint64_t mailId = body.value("mailId", std::uint64_t{0});
        if (action == "read") {
            const auto res = target.mail().mark_read(characterId, mailId);
            nlohmann::json out = target.mail().snapshot_json(characterId);
            out["ok"] = res.ok;
            out["error"] = res.error;
            return json_reply(res.ok ? 200 : 400, out.dump());
        }
        if (action == "claim") {
            const auto res = target.mail().claim(characterId, mailId);
            nlohmann::json out = target.mail().snapshot_json(characterId);
            out["ok"] = res.ok;
            out["error"] = res.error;
            out["coinClaimed"] = res.coinClaimed;
            out["itemsClaimed"] = res.itemsClaimed;
            return json_reply(res.ok ? 200 : 400, out.dump());
        }
        if (action == "claim_all") {
            const auto res = target.mail().claim_all(characterId);
            nlohmann::json out = target.mail().snapshot_json(characterId);
            out["ok"] = res.ok;
            out["error"] = res.error;
            out["coinClaimed"] = res.coinClaimed;
            out["itemsClaimed"] = res.itemsClaimed;
            out["claimedCount"] = res.claimedCount;
            return json_reply(res.ok ? 200 : 400, out.dump());
        }
        if (action == "delete") {
            const bool force = body.value("force", false);
            const auto res = target.mail().remove(characterId, mailId, force);
            nlohmann::json out = target.mail().snapshot_json(characterId);
            out["ok"] = res.ok;
            out["error"] = res.error;
            return json_reply(res.ok ? 200 : 400, out.dump());
        }
        return json_reply(400, nlohmann::json{{"error", "unknown action"}}.dump());
    });
}

service::HttpResponse get_seasons(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    if (!caller(access, context, refusal)) {
        return refusal;
    }
    const commands::QueryArguments query(context.request);
    const std::string characterId = url_decode(query.text("characterId").value_or(""));
    return in_world(services, [characterId](world::World& target) -> service::HttpResponse {
        return json_reply(200, target.seasons().snapshot_json(characterId).dump());
    });
}

service::HttpResponse post_quests(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    const auto adminSteam = caller(access, context, refusal);
    if (!adminSteam) {
        return refusal;
    }
    nlohmann::json body;
    try {
        body = context.request.body.empty() ? nlohmann::json::object() : nlohmann::json::parse(context.request.body);
    } catch (const std::exception&) {
        return json_reply(400, nlohmann::json{{"error", "invalid JSON body"}}.dump());
    }
    if (!body.is_object()) {
        return json_reply(400, nlohmann::json{{"error", "body must be a JSON object"}}.dump());
    }
    const std::string action = body.value("action", std::string{});
    if (action != "complete_step") {
        return json_reply(400, nlohmann::json{{"error", "unsupported action (expected complete_step)"}}.dump());
    }
    const std::string characterId = body.value("characterId", std::string{});
    const std::string objectiveId = body.value("objectiveId", std::string{});
    if (characterId.empty() || objectiveId.empty()) {
        return json_reply(400, nlohmann::json{{"error", "characterId and objectiveId are required"}}.dump());
    }
    std::optional<std::uint8_t> taskIndex;
    if (body.contains("taskIndex") && !body["taskIndex"].is_null()) {
        if (!body["taskIndex"].is_number_integer()) {
            return json_reply(400, nlohmann::json{{"error", "taskIndex must be an integer"}}.dump());
        }
        const int raw = body["taskIndex"].get<int>();
        if (raw < 0 || raw > 255) {
            return json_reply(400, nlohmann::json{{"error", "taskIndex out of range (0..255)"}}.dump());
        }
        taskIndex = static_cast<std::uint8_t>(raw);
    }
    const std::string adminId = *adminSteam;
    return in_world(services, [adminId, characterId, objectiveId, taskIndex](world::World& target) -> service::HttpResponse {
        world::Entity* entity = target.find_character(characterId);
        if (entity == nullptr) {
            log::write("admin: quests complete_step REJECTED admin=%s character=%s objective=%s reason=character_not_in_world",
                       adminId.c_str(), characterId.c_str(), objectiveId.c_str());
            return json_reply(409, nlohmann::json{{"ok", false}, {"error", "the character is not in the world"}}.dump());
        }
        const auto res = target.quests().admin_complete_step(*entity, objectiveId, taskIndex);
        log::write("admin: quests complete_step admin=%s character=%s objective=%s taskIndex=%d taskId=%s ok=%d completed=%d error=%s",
                   adminId.c_str(), characterId.c_str(),
                   (res.objectiveId.empty() ? objectiveId : res.objectiveId).c_str(),
                   taskIndex.has_value() ? static_cast<int>(*taskIndex) : static_cast<int>(res.taskIndex),
                   res.taskId.c_str(), res.ok ? 1 : 0, res.objectiveCompleted ? 1 : 0, res.error.c_str());
        nlohmann::json out{{"ok", res.ok},
                           {"characterId", characterId},
                           {"objectiveId", res.objectiveId.empty() ? objectiveId : res.objectiveId},
                           {"taskIndex", res.taskIndex},
                           {"taskId", res.taskId},
                           {"objectiveCompleted", res.objectiveCompleted}};
        if (!res.error.empty()) {
            out["error"] = res.error;
        }
        return json_reply(res.ok ? 200 : 400, out.dump());
    });
}

service::HttpResponse post_seasons(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    if (!caller(access, context, refusal)) {
        return refusal;
    }
    nlohmann::json body;
    try {
        body = context.request.body.empty() ? nlohmann::json::object() : nlohmann::json::parse(context.request.body);
    } catch (const std::exception&) {
        return json_reply(400, nlohmann::json{{"error", "invalid JSON body"}}.dump());
    }
    if (!body.is_object()) {
        return json_reply(400, nlohmann::json{{"error", "body must be a JSON object"}}.dump());
    }
    const std::string action = body.value("action", std::string{});
    const std::string characterId = body.value("characterId", std::string{});
    if (characterId.empty()) {
        return json_reply(400, nlohmann::json{{"error", "characterId is required"}}.dump());
    }
    return in_world(services, [action, characterId, body](world::World& target) -> service::HttpResponse {
        if (action == "award_xp") {
            const std::uint64_t amount = body.value("amount", std::uint64_t{0});
            const std::string source = body.value("source", std::string{"admin"});
            const auto res = target.seasons().award_xp(characterId, amount, source);
            nlohmann::json out = target.seasons().snapshot_json(characterId);
            out["ok"] = res.ok;
            out["grantedAmount"] = res.grantedAmount;
            return json_reply(res.ok ? 200 : 400, out.dump());
        }
        if (action == "claim_level") {
            const std::uint32_t level = body.value("level", 0U);
            const std::string track = body.value("track", std::string{"free"});
            const auto res = target.seasons().claim_level(characterId, level, track);
            nlohmann::json out = target.seasons().snapshot_json(characterId);
            out["ok"] = res.ok;
            if (!res.error.empty()) {
                out["error"] = res.error;
            }
            out["claim"] = {{"level", res.level}, {"track", res.track}, {"coinCents", res.coinCents},
                            {"azoth", res.azoth}, {"standing", res.standing}, {"items", res.items}};
            return json_reply(res.ok ? 200 : 400, out.dump());
        }
        if (action == "claim_all") {
            const nlohmann::json summary = target.seasons().claim_all_available(characterId);
            nlohmann::json out = target.seasons().snapshot_json(characterId);
            out["ok"] = true;
            out["claimSummary"] = summary;
            return json_reply(200, out.dump());
        }
        if (action == "stamp_square") {
            const std::uint32_t square = body.value("square", 99U);
            const bool useWild = body.value("useWildStamp", false);
            const auto res = target.seasons().stamp_square(characterId, square, useWild);
            nlohmann::json out = target.seasons().snapshot_json(characterId);
            out["ok"] = res.ok;
            if (!res.error.empty()) {
                out["error"] = res.error;
            }
            return json_reply(res.ok ? 200 : 400, out.dump());
        }
        if (action == "complete_card" || action == "new_card") {
            const auto res = target.seasons().complete_card(characterId);
            nlohmann::json out = target.seasons().snapshot_json(characterId);
            out["ok"] = res.ok;
            if (!res.error.empty()) {
                out["error"] = res.error;
            }
            out["xpGranted"] = res.xpGranted;
            return json_reply(res.ok ? 200 : 400, out.dump());
        }
        if (action == "reroll_card") {
            const auto res = target.seasons().reroll_card(characterId);
            nlohmann::json out = target.seasons().snapshot_json(characterId);
            out["ok"] = res.ok;
            return json_reply(res.ok ? 200 : 400, out.dump());
        }
        if (action == "claim_chapter") {
            const std::uint32_t chapter = body.value("chapter", 0U);
            const auto res = target.seasons().claim_chapter(characterId, chapter);
            nlohmann::json out = target.seasons().snapshot_json(characterId);
            out["ok"] = res.ok;
            if (!res.error.empty()) {
                out["error"] = res.error;
            }
            out["chapterReward"] = {{"chapter", res.chapter}, {"xpGranted", res.xpGranted},
                                    {"coinCents", res.coinCents}, {"azoth", res.azoth}, {"items", res.items}};
            return json_reply(res.ok ? 200 : 400, out.dump());
        }
        return json_reply(400, nlohmann::json{{"error", "action must be award_xp, claim_level, claim_all, stamp_square, complete_card, new_card, reroll_card, or claim_chapter"}}.dump());
    });
}

service::HttpResponse get_invasions(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    if (!caller(access, context, refusal)) {
        return refusal;
    }
    return in_world(services, [](world::World& target) -> service::HttpResponse {
        return json_reply(200, target.invasions().snapshot_json().dump());
    });
}

service::HttpResponse post_invasions(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    if (!caller(access, context, refusal)) {
        return refusal;
    }
    nlohmann::json body;
    try {
        body = context.request.body.empty() ? nlohmann::json::object() : nlohmann::json::parse(context.request.body);
    } catch (const std::exception&) {
        return json_reply(400, nlohmann::json{{"error", "invalid JSON body"}}.dump());
    }
    if (!body.is_object()) {
        return json_reply(400, nlohmann::json{{"error", "body must be a JSON object"}}.dump());
    }
    const std::string action = body.value("action", std::string{});
    return in_world(services, [action, body](world::World& target) -> service::HttpResponse {
        if (action == "opt_in" || action == "opt_out") {
            std::string cid = body.value("characterId", std::string{});
            if (cid.empty()) {
                for (const auto& [eid, ent] : target.entities()) {
                    (void)eid;
                    if (ent.kind == world::EntityKind::player) {
                        cid = ent.characterId;
                        break;
                    }
                }
            }
            if (cid.empty()) {
                return json_reply(400, nlohmann::json{{"error", "give characterId or have an online player"}}.dump());
            }
            const bool changed = action == "opt_in" ? target.invasions().opt_in(cid) : target.invasions().opt_out(cid);
            nlohmann::json out = target.invasions().snapshot_json();
            out["characterId"] = cid;
            out["changed"] = changed;
            return json_reply(200, out.dump());
        }
        if (action == "start") {
            const std::uint16_t tid = static_cast<std::uint16_t>(body.value("territoryId", 6));
            if (body.contains("characterId") && body["characterId"].is_string() && !body["characterId"].get<std::string>().empty()) {
                (void)target.invasions().opt_in(body["characterId"].get<std::string>());
            }
            const auto id = target.invasions().start_invasion(tid);
            if (!id) {
                return json_reply(409, nlohmann::json{{"error", "could not start invasion (already active or creature data unavailable)"}}.dump());
            }
            nlohmann::json out = target.invasions().snapshot_json();
            out["startedId"] = *id;
            return json_reply(200, out.dump());
        }
        if (action == "stop") {
            const bool stopped = target.invasions().stop_invasion();
            nlohmann::json out = target.invasions().snapshot_json();
            out["stopped"] = stopped;
            return json_reply(200, out.dump());
        }
        return json_reply(400, nlohmann::json{{"error", "action must be opt_in, opt_out, start, or stop"}}.dump());
    });
}

service::HttpResponse post_mounts(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    const auto steamId = caller(access, context, refusal);
    if (!steamId) {
        return refusal;
    }
    json body;
    std::string parseErr;
    if (!parse_json_object(context.request.body, false, body, parseErr)) {
        return message(400, parseErr);
    }
    const std::string wanted = body.contains("characterId") && body["characterId"].is_string()
                                   ? body["characterId"].get<std::string>()
                                   : std::string{};
    const std::string action = body.contains("action") && body["action"].is_string()
                                   ? body["action"].get<std::string>()
                                   : std::string{"unlock"};
    const std::string mountId = body.contains("mountId") && body["mountId"].is_string()
                                    ? body["mountId"].get<std::string>()
                                    : std::string{world::mount_rules::kMountMoonshadowId};
    const std::string mountName = body.contains("mountName") && body["mountName"].is_string()
                                      ? body["mountName"].get<std::string>()
                                      : std::string{};
    const std::string mountType = body.contains("mountType") && body["mountType"].is_string()
                                      ? body["mountType"].get<std::string>()
                                      : std::string{};
    const std::uint32_t tier = body.contains("tier") && body["tier"].is_number_unsigned()
                                   ? body["tier"].get<std::uint32_t>()
                                   : 1U;
    return in_world(services, [=](world::World& target) -> service::HttpResponse {
        const auto characterId = stage_b_character(target, wanted);
        if (!characterId) {
            return message(wanted.empty() ? 400 : 404, wanted.empty() ? "give characterId" : kNoCharacter);
        }
        if (action == "unlock") {
            const auto res = target.mounts().unlock(*characterId, mountId, mountName, mountType);
            if (!res.ok()) {
                return message(400, world::mount_error_text(res.error));
            }
        } else if (action == "select") {
            const auto res = target.mounts().select(*characterId, mountId);
            if (!res.ok()) {
                return message(400, world::mount_error_text(res.error));
            }
        } else if (action == "summon") {
            const auto res = target.mounts().summon(*characterId);
            if (!res.ok()) {
                return message(400, world::mount_error_text(res.error));
            }
        } else if (action == "sprint") {
            const auto res = target.mounts().sprint(*characterId);
            if (!res.ok()) {
                return message(400, world::mount_error_text(res.error));
            }
        } else if (action == "dismount") {
            const auto res = target.mounts().dismount(*characterId, "admin");
            if (!res.ok()) {
                return message(400, world::mount_error_text(res.error));
            }
        } else if (action == "feed") {
            const auto res = target.mounts().feed(*characterId, tier);
            if (!res.ok()) {
                return message(400, world::mount_error_text(res.error));
            }
        } else {
            return message(400, "unknown action (expected unlock, select, summon, sprint, dismount, feed)");
        }
        return json_reply(200, mounts_json(target, *characterId).dump());
    });
}


// Phase 5C: gear salvage, gear repair, and the repair parts of a character.
json salvage_repair_json(world::World& target, const std::string& characterId) {
    world::Inventory& inventory = target.inventory();
    const auto holdings = inventory.holdings(characterId);
    json damaged = json::array();
    json gear = json::array();
    std::uint64_t coin = 0;
    if (holdings) {
        coin = holdings->wallet.coin;
        const auto add = [&](const world::ItemInstance& item, int container, std::uint32_t slot) {
            if (item.maxDurability > 0 && item.durability < item.maxDurability) {
                damaged.push_back({{"container", container}, {"slot", slot}, {"itemId", item.itemId}, {"durability", item.durability},
                                   {"maxDurability", item.maxDurability}});
            }
            if (container == state::kContainerBag && inventory.salvageable_gear(item.itemId)) {
                gear.push_back({{"slot", slot}, {"itemId", item.itemId}, {"quantity", item.quantity},
                                {"locked", (item.flags & world::kItemLocked) != 0}});
            }
        };
        for (std::uint32_t slot = 0; slot < holdings->bag.slots.size(); ++slot) {
            if (holdings->bag.slots[slot].item) {
                add(*holdings->bag.slots[slot].item, state::kContainerBag, slot);
            }
        }
        for (const auto& [slot, entry] : holdings->equipment.slots) {
            if (entry.item) {
                add(*entry.item, state::kContainerPaperdoll, slot);
            }
        }
    }
    return json{
        {"characterId", characterId},
        {"coin", coin},
        {"repairParts", inventory.repair_parts(characterId)},
        {"repairPartsCap", world::Inventory::kRepairPartsCap},
        {"deathDurabilityLossPercent", target.solo_tuning().deathDurabilityLossPercent},
        {"damagedGear", std::move(damaged)},
        {"salvageableGear", std::move(gear)},
    };
}

std::string salvage_repair_character(const json& body) {
    if (body.contains("characterId") && body["characterId"].is_string()) {
        return body["characterId"].get<std::string>();
    }
    if (body.contains("character") && body["character"].is_string()) {
        return body["character"].get<std::string>();
    }
    return {};
}

service::HttpResponse get_salvage_repair(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    const auto steamId = caller(access, context, refusal);
    if (!steamId) {
        return refusal;
    }
    const commands::QueryArguments query(context.request);
    const std::string wanted = query.text("characterId").value_or(query.text("character").value_or(""));
    return in_world(services, [wanted](world::World& target) -> service::HttpResponse {
        const auto characterId = stage_b_character(target, wanted);
        if (!characterId) {
            return message(wanted.empty() ? 400 : 404, wanted.empty() ? "give characterId=ID" : kNoCharacter);
        }
        return json_reply(200, salvage_repair_json(target, *characterId).dump());
    });
}

service::HttpResponse post_salvage_repair(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    const auto steamId = caller(access, context, refusal);
    if (!steamId) {
        return refusal;
    }
    json body;
    std::string parseErr;
    if (!parse_json_object(context.request.body, false, body, parseErr)) {
        return message(400, parseErr);
    }
    const std::string wanted = salvage_repair_character(body);
    const std::string action = body.contains("action") && body["action"].is_string() ? body["action"].get<std::string>() : std::string{};
    const auto whole = [&](const char* key, std::uint32_t fallback) -> std::uint32_t {
        if (body.contains(key) && body[key].is_number_unsigned()) {
            return body[key].get<std::uint32_t>();
        }
        return fallback;
    };
    const std::uint32_t slot = whole("slot", 0);
    const std::uint32_t quantity = whole("quantity", 1);
    const int container = static_cast<int>(whole("container", 1));
    const bool useRepairKit = body.contains("useRepairKit") && body["useRepairKit"].is_boolean() && body["useRepairKit"].get<bool>();
    const bool hasParts = body.contains("repairParts") && body["repairParts"].is_number_unsigned();
    const std::uint64_t parts = hasParts ? body["repairParts"].get<std::uint64_t>() : 0;
    return in_world(services, [=](world::World& target) -> service::HttpResponse {
        const auto characterId = stage_b_character(target, wanted);
        if (!characterId) {
            return message(wanted.empty() ? 400 : 404, wanted.empty() ? "give characterId" : kNoCharacter);
        }
        json outcome;
        if (action == "salvage") {
            const world::SalvageResult r = target.inventory().salvage(*characterId, slot, quantity);
            outcome = {{"ok", r.ok()}, {"itemId", r.itemId}, {"salvaged", r.salvaged}, {"coin", r.coin}, {"repairParts", r.repairParts},
                       {"error", r.ok() ? "" : (r.error != world::ItemError::none ? world::item_error_text(r.error) : r.detail)}};
        } else if (action == "repair" || action == "repairAll") {
            const world::RepairResult r = action == "repair" ? target.inventory().repair_item(*characterId, container, slot, useRepairKit)
                                                             : target.inventory().repair_all(*characterId, useRepairKit);
            outcome = {{"ok", r.ok()}, {"repaired", r.repaired}, {"kitsUsed", r.kitsUsed}, {"coinCost", r.coinCost},
                       {"repairPartsCost", r.repairPartsCost},
                       {"error", r.ok() ? "" : (r.error != world::ItemError::none && r.detail.empty() ? world::item_error_text(r.error) : r.detail)}};
        } else if (action == "setRepairParts") {
            if (!hasParts) {
                return message(400, "give repairParts (0 to 2000)");
            }
            outcome = {{"ok", target.inventory().set_repair_parts(*characterId, parts)}};
        } else {
            return message(400, "unknown action (expected salvage, repair, repairAll, setRepairParts)");
        }
        json reply = salvage_repair_json(target, *characterId);
        reply["action"] = action;
        reply["result"] = std::move(outcome);
        return json_reply(200, reply.dump());
    });
}

json endgame_json(world::World& target, const std::string& characterId) {
    world::Inventory& inventory = target.inventory();
    const auto holdings = inventory.holdings(characterId);
    const gamedata::CraftingData* craftData = target.crafting().data();
    std::uint64_t umbralShards = 0;
    json upgradable = json::array();
    json gems = json::array();
    if (holdings) {
        const auto inspectItem = [&](const world::ItemInstance& item, int container, std::uint32_t slot) {
            if (item.gearScore >= world::Inventory::kUmbralMinGearScore && item.gearScore < world::Inventory::kUmbralMaxGearScore) {
                upgradable.push_back({{"container", container}, {"slot", slot}, {"itemId", item.itemId},
                                      {"gearScore", item.gearScore},
                                      {"nextStepCost", world::Inventory::umbral_upgrade_cost(item.gearScore, item.gearScore + 1)},
                                      {"toMaxCost", world::Inventory::umbral_upgrade_cost(item.gearScore, world::Inventory::kUmbralMaxGearScore)}});
            }
            if (container == state::kContainerBag) {
                if (item.itemId == world::Inventory::kUmbralShardItemId && (item.flags & world::kItemLocked) == 0) {
                    umbralShards += item.quantity;
                }
                if (craftData != nullptr && craftData->loaded()) {
                    if (const gamedata::CraftResource* res = craftData->resource_of(item.itemId);
                        res != nullptr && (res->socket == "Gem" || res->socket == "Runeglass")) {
                        gems.push_back({{"slot", slot}, {"itemId", item.itemId}, {"quantity", item.quantity},
                                        {"socket", res->socket}, {"locked", (item.flags & world::kItemLocked) != 0}});
                    }
                }
            }
        };
        for (std::uint32_t slot = 0; slot < holdings->bag.slots.size(); ++slot) {
            if (holdings->bag.slots[slot].item) {
                inspectItem(*holdings->bag.slots[slot].item, state::kContainerBag, slot);
            }
        }
        for (const auto& [slot, entry] : holdings->equipment.slots) {
            if (entry.item) {
                inspectItem(*entry.item, state::kContainerPaperdoll, slot);
            }
        }
    }
    const auto skillView = target.skills().view(characterId);
    const std::uint64_t azoth = skillView ? world::Skills::balance(skillView->skills, world::kAzothCurrency) : 0;
    return json{
        {"characterId", characterId},
        {"azoth", azoth},
        {"freeFastTravelAndRespec", target.solo_tuning().freeFastTravelAndRespec},
        {"umbralShards", umbralShards},
        {"umbralMinGearScore", world::Inventory::kUmbralMinGearScore},
        {"umbralMaxGearScore", world::Inventory::kUmbralMaxGearScore},
        {"upgradableGear", std::move(upgradable)},
        {"gemsInBag", std::move(gems)},
    };
}

service::HttpResponse get_endgame(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    const auto steamId = caller(access, context, refusal);
    if (!steamId) {
        return refusal;
    }
    const commands::QueryArguments query(context.request);
    const std::string wanted = query.text("characterId").value_or(query.text("character").value_or(""));
    return in_world(services, [wanted](world::World& target) -> service::HttpResponse {
        const auto characterId = stage_b_character(target, wanted);
        if (!characterId) {
            return message(wanted.empty() ? 400 : 404, wanted.empty() ? "give characterId" : kNoCharacter);
        }
        return json_reply(200, endgame_json(target, *characterId).dump());
    });
}

service::HttpResponse post_endgame(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    const auto steamId = caller(access, context, refusal);
    if (!steamId) {
        return refusal;
    }
    json body;
    std::string parseErr;
    if (!parse_json_object(context.request.body, false, body, parseErr)) {
        return message(400, parseErr);
    }
    const std::string wanted = salvage_repair_character(body);
    const std::string action = body.contains("action") && body["action"].is_string() ? body["action"].get<std::string>() : std::string{};
    const auto whole = [&](const char* key, std::uint32_t fallback) -> std::uint32_t {
        if (body.contains(key) && body[key].is_number_unsigned()) {
            return body[key].get<std::uint32_t>();
        }
        return fallback;
    };
    const int container = static_cast<int>(whole("container", 1));
    const std::uint32_t slot = whole("slot", 0);
    const std::uint32_t targetGs = whole("targetGearScore", 0);
    const std::uint32_t gemBagSlot = whole("gemBagSlot", 0);
    const std::string weapon = body.contains("weapon") && body["weapon"].is_string() ? body["weapon"].get<std::string>() : std::string{};
    return in_world(services, [=](world::World& target) -> service::HttpResponse {
        const auto characterId = stage_b_character(target, wanted);
        if (!characterId) {
            return message(wanted.empty() ? 400 : 404, wanted.empty() ? "give characterId" : kNoCharacter);
        }
        json outcome;
        if (action == "upgradeUmbral") {
            const world::UmbralUpgradeResult r = target.inventory().upgrade_gear_umbral(*characterId, container, slot, targetGs);
            outcome = {{"ok", r.ok()}, {"itemId", r.itemId}, {"gearScoreBefore", r.gearScoreBefore},
                       {"gearScoreAfter", r.gearScoreAfter}, {"shardsSpent", r.shardsSpent}, {"shardsRemaining", r.shardsRemaining},
                       {"error", r.ok() ? "" : (!r.detail.empty() ? r.detail : world::item_error_text(r.error))}};
        } else if (action == "socketGem") {
            const world::GemSocketResult r = target.inventory().socket_gem(*characterId, container, slot, gemBagSlot);
            outcome = {{"ok", r.ok()}, {"targetItemId", r.targetItemId}, {"gemItemId", r.gemItemId}, {"gemPerkId", r.gemPerkId},
                       {"replacedPerkId", r.replacedPerkId}, {"perkSlot", r.perkSlot}, {"isRuneglass", r.isRuneglass},
                       {"error", r.ok() ? "" : (!r.detail.empty() ? r.detail : world::item_error_text(r.error))}};
        } else if (action == "respecMastery") {
            if (weapon.empty()) {
                return message(400, "give weapon (e.g. SwordAbilityTable)");
            }
            const world::SkillResult r = target.skills().reset_tree(*characterId, gamedata::progression_id(weapon));
            outcome = {{"ok", r.ok()}, {"rank", r.rank}, {"freePoints", r.freePoints},
                       {"error", r.ok() ? "" : world::progress_error_text(r.error)}};
        } else {
            return message(400, "unknown action (expected upgradeUmbral, socketGem, respecMastery)");
        }
        json reply = endgame_json(target, *characterId);
        reply["action"] = action;
        reply["result"] = std::move(outcome);
        return json_reply(200, reply.dump());
    });
}

service::HttpResponse get_fishing(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    const auto steamId = caller(access, context, refusal);
    if (!steamId) {
        return refusal;
    }
    const commands::QueryArguments query(context.request);
    const std::string wantedChar = query.text("characterId").value_or(query.text("character").value_or(""));
    return in_world(services, [steamId = *steamId, wantedChar](world::World& target) {
        const auto* fd = target.fishing().data();
        std::optional<std::string_view> filterChar;
        if (!wantedChar.empty()) {
            filterChar = wantedChar;
        }
        const auto records = target.store().list_fishing_records(filterChar);
        json bests = json::array();
        for (const auto& rec : records) {
            const double lbs = std::round((static_cast<double>(rec.bestWeightGrams) / 453.59237) * 100.0) / 100.0;
            bests.push_back({
                {"characterId", rec.characterId},
                {"itemId", rec.itemId},
                {"bestWeightGrams", rec.bestWeightGrams},
                {"bestWeightLbs", lbs},
                {"catchCount", rec.catchCount},
                {"lastCaughtAt", rec.lastCaughtAt},
            });
        }
        json reply = {
            {"loaded", fd != nullptr && fd->loaded()},
            {"schemaVersion", target.store().schema_version()},
            {"personalBestCount", target.store().count_fishing_records(filterChar)},
            {"personalBests", std::move(bests)},
            {"counts", {
                {"baits", fd != nullptr ? fd->baits().size() : 0},
                {"waterTypes", fd != nullptr ? fd->water_types().size() : 0},
                {"behaviors", fd != nullptr ? fd->behaviors().size() : 0},
                {"poles", fd != nullptr ? fd->poles().size() : 0},
                {"catchables", fd != nullptr ? fd->catchables().size() : 0},
                {"hotspots", fd != nullptr ? fd->hotspots().size() : 0},
            }},
        };
        if (const auto account = target.store().find_account_of_steam_id(steamId)) {
            std::string selected;
            int best = 0;
            for (const state::Character& ch : target.store().list_characters(account->personaId)) {
                const world::Entity* entity = target.find_character(ch.characterId);
                const int score = entity == nullptr ? 1 : entity->owner != 0 ? 3 : 2;
                if (wantedChar.empty() ? score > best : ch.characterId == wantedChar) {
                    selected = ch.characterId;
                    best = score;
                }
            }
            if (!selected.empty()) {
                if (const auto* st = target.fishing().session(selected)) {
                    reply["session"] = {
                        {"characterId", selected},
                        {"phase", world::fishing_phase_text(st->phase)},
                        {"baitBoxOpen", st->baitBoxOpen},
                        {"equippedBaitId", st->equippedBaitId},
                        {"waterTypeId", st->waterTypeId},
                        {"totalCatches", st->totalCatches},
                        {"personalBestCount", st->personalBestLbs.size()},
                    };
                }
            }
        }
        return json_reply(200, reply.dump());
    });
}

service::HttpResponse post_fishing(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    const auto steamId = caller(access, context, refusal);
    if (!steamId) {
        return refusal;
    }
    json body;
    std::string parseErr;
    if (!parse_json_object(context.request.body, false, body, parseErr)) {
        return message(400, parseErr);
    }
    std::string action;
    std::string wantedChar;
    if (!read_string(body, "action", action, "", parseErr) || action.empty()) {
        return message(400, parseErr.empty() ? "missing string field 'action'" : parseErr);
    }
    if (!read_string(body, "character", wantedChar, "", parseErr)) {
        return message(400, parseErr);
    }
    std::string baitId;
    float distance = 10.0F;
    std::string waterType;
    std::uint16_t territoryId = 0;
    if (action == "equip_bait") {
        if (!read_string(body, "baitId", baitId, "", parseErr)) {
            return message(400, parseErr);
        }
    } else if (action == "cast") {
        if (!read_float(body, "distance", distance, 10.0F, parseErr) ||
            !read_string(body, "waterType", waterType, "", parseErr)) {
            return message(400, parseErr);
        }
    } else if (action == "catch") {
        if (!read_u16(body, "territoryId", territoryId, static_cast<std::uint16_t>(0), parseErr)) {
            return message(400, parseErr);
        }
    }
    return in_world(services, [steamId = *steamId, wantedChar, action, baitId, distance, waterType, territoryId](world::World& target) -> service::HttpResponse {
        const auto account = target.store().find_account_of_steam_id(steamId);
        if (!account) {
            return message(404, kNoCharacter);
        }
        std::string selected;
        int best = 0;
        for (const state::Character& ch : target.store().list_characters(account->personaId)) {
            const world::Entity* e = target.find_character(ch.characterId);
            const int score = e == nullptr ? 1 : e->owner != 0 ? 3 : 2;
            if (wantedChar.empty() ? score > best : ch.characterId == wantedChar) {
                selected = ch.characterId;
                best = score;
            }
        }
        world::Entity* entity = selected.empty() ? nullptr : target.find_character(selected);
        if (entity == nullptr) {
            return message(404, "no active player entity");
        }
        if (action == "equip_bait") {
            const auto res = target.fishing().apply_bait(*entity, baitId);
            if (!res.ok()) return message(400, world::fishing_error_text(res.error));
            return json_reply(200, json{{"ok", true}, {"baitId", res.baitId}, {"category", res.category}}.dump());
        }
        if (action == "cast") {
            state::WorldPosition pos = entity->position;
            pos.x += distance;
            const auto res = target.fishing().cast(*entity, pos, distance, waterType);
            if (!res.ok()) return message(400, world::fishing_error_text(res.error));
            return json_reply(200, json{{"ok", true}, {"waterTypeId", res.waterTypeId}, {"nibbleWaitSec", res.nibbleWaitSec}}.dump());
        }
        if (action == "catch") {
            const auto res = target.fishing().complete_catch(*entity, territoryId);
            if (!res.ok()) return message(400, world::fishing_error_text(res.error));
            return json_reply(200, json{
                {"ok", true},
                {"catchableId", res.catchableId},
                {"weightLbs", res.weightLbs},
                {"lengthIn", res.lengthIn},
                {"isPersonalBest", res.isPersonalBest},
                {"baitConsumed", res.baitConsumed},
                {"fishingXpAwarded", res.fishingXpAwarded},
                {"characterXpAwarded", res.characterXpAwarded},
                {"territoryStandingAwarded", res.territoryStandingAwarded},
            }.dump());
        }
        return message(400, "unknown fishing action '" + action + "'");
    });
}


service::HttpResponse get_storage(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    const auto steamId = caller(access, context, refusal);
    if (!steamId) {
        return refusal;
    }
    const commands::QueryArguments query(context.request);
    const std::string wantedChar = query.text("character").value_or("");
    const std::string settlementParam = query.text("settlement").value_or("");
    const std::string sortMode = query.text("sort").value_or("slot");
    return in_world(services, [steamId = *steamId, wantedChar, settlementParam, sortMode](world::World& target) {
        const auto account = target.store().find_account_of_steam_id(steamId);
        std::string selected;
        if (account) {
            int best = 0;
            for (const state::Character& ch : target.store().list_characters(account->personaId)) {
                const world::Entity* e = target.find_character(ch.characterId);
                const int score = e == nullptr ? 1 : e->owner != 0 ? 3 : 2;
                if (wantedChar.empty() ? score > best : ch.characterId == wantedChar) {
                    selected = ch.characterId;
                    best = score;
                }
            }
        }
        if (selected.empty()) {
            json settlementsJson = json::array();
            for (const world::SettlementInfo& s : world::StorageShed::settlements()) {
                settlementsJson.push_back({{"id", s.id}, {"name", s.name}, {"slug", s.slug}});
            }
            return json_reply(200, json{{"character", nullptr}, {"settlements", settlementsJson}}.dump());
        }
        if (!settlementParam.empty()) {
            const world::SettlementInfo* info = world::StorageShed::find_settlement_by_name(settlementParam);
            if (info == nullptr) {
                return message(400, "unknown settlement '" + settlementParam + "'");
            }
            const auto summary = target.storage_shed().shed_summary(selected, info->id, sortMode);
            json reply = target.storage_shed().summary_to_json(summary);
            reply["character"] = selected;
            reply["sort"] = sortMode;
            return json_reply(200, reply.dump());
        }
        const auto all = target.storage_shed().all_sheds_summary(selected);
        json shedsJson = json::array();
        for (const auto& s : all) {
            shedsJson.push_back(target.storage_shed().summary_to_json(s));
        }
        return json_reply(200, json{{"character", selected}, {"settlementCount", shedsJson.size()}, {"sheds", shedsJson}}.dump());
    });
}

service::HttpResponse post_storage(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    const auto steamId = caller(access, context, refusal);
    if (!steamId) {
        return refusal;
    }
    json body;
    std::string parseErr;
    if (!parse_json_object(context.request.body, false, body, parseErr)) {
        return message(400, parseErr);
    }
    std::string action;
    std::string wantedChar;
    if (!read_string(body, "action", action, "", parseErr) || action.empty()) {
        return message(400, parseErr.empty() ? "missing string field 'action'" : parseErr);
    }
    if (!read_string(body, "character", wantedChar, "", parseErr)) {
        return message(400, parseErr);
    }
    return in_world(services, [steamId = *steamId, wantedChar, action, body](world::World& target) -> service::HttpResponse {
        const auto account = target.store().find_account_of_steam_id(steamId);
        if (!account) {
            return message(404, kNoCharacter);
        }
        std::string selected;
        int best = 0;
        for (const state::Character& ch : target.store().list_characters(account->personaId)) {
            const world::Entity* e = target.find_character(ch.characterId);
            const int score = e == nullptr ? 1 : e->owner != 0 ? 3 : 2;
            if (wantedChar.empty() ? score > best : ch.characterId == wantedChar) {
                selected = ch.characterId;
                best = score;
            }
        }
        if (selected.empty()) {
            return message(404, kNoCharacter);
        }
        auto parse_settlement = [](const json& obj, const char* key) -> std::optional<std::uint32_t> {
            if (!obj.contains(key)) return std::nullopt;
            std::uint32_t id = 0;
            std::string dummyErr;
            if (read_u32(obj, key, id, 0U, dummyErr)) {
                return world::StorageShed::find_settlement(id) != nullptr ? std::optional<std::uint32_t>(id) : std::nullopt;
            }
            if (obj[key].is_string()) {
                if (const auto* info = world::StorageShed::find_settlement_by_name(obj[key].get<std::string>())) {
                    return info->id;
                }
            }
            return std::nullopt;
        };
        auto parse_opt_qty = [](const json& obj, std::optional<std::uint32_t>& out, std::string& err) -> bool {
            if (!obj.contains("quantity")) return true;
            std::uint32_t q = 0;
            if (!read_u32(obj, "quantity", q, 0U, err)) return false;
            out = q;
            return true;
        };
        std::string fieldErr;
        if (action == "deposit") {
            const auto sid = parse_settlement(body, "settlementId");
            if (!sid) return message(400, "invalid or missing settlementId");
            std::uint32_t slot = 0;
            std::optional<std::uint32_t> qty;
            if (!read_u32(body, "bagSlot", slot, 0U, fieldErr) || !parse_opt_qty(body, qty, fieldErr)) {
                return message(400, fieldErr);
            }
            const auto res = target.storage_shed().deposit(selected, *sid, slot, qty);
            if (!res.ok()) return message(400, world::storage_error_text(res.error));
            return json_reply(200, json{
                {"ok", true},
                {"storageItemId", res.item.storageItemId},
                {"settlementId", res.item.settlementId},
                {"itemId", res.item.itemId},
                {"quantity", res.item.quantity},
                {"currentWeightTenths", res.currentWeightTenths},
                {"maxWeightTenths", res.maxWeightTenths},
            }.dump());
        }
        if (action == "withdraw") {
            std::uint64_t storageItemId = 0;
            std::optional<std::uint32_t> qty;
            if (!read_u64(body, "storageItemId", storageItemId, 0ULL, fieldErr) || !parse_opt_qty(body, qty, fieldErr)) {
                return message(400, fieldErr);
            }
            const auto res = target.storage_shed().withdraw(selected, storageItemId, qty);
            if (!res.ok()) return message(400, world::storage_error_text(res.error));
            return json_reply(200, json{
                {"ok", true},
                {"storageItemId", storageItemId},
                {"remainingQuantity", res.item.quantity},
                {"currentWeightTenths", res.currentWeightTenths},
                {"maxWeightTenths", res.maxWeightTenths},
            }.dump());
        }
        if (action == "transfer") {
            std::uint64_t storageItemId = 0;
            if (!read_u64(body, "storageItemId", storageItemId, 0ULL, fieldErr)) {
                return message(400, fieldErr);
            }
            const auto targetSid = parse_settlement(body, "targetSettlementId");
            if (!targetSid) return message(400, "invalid or missing targetSettlementId");
            std::optional<std::uint32_t> qty;
            if (!parse_opt_qty(body, qty, fieldErr)) {
                return message(400, fieldErr);
            }
            const auto res = target.storage_shed().transfer(selected, storageItemId, *targetSid, qty);
            if (!res.ok()) return message(400, world::storage_error_text(res.error));
            return json_reply(200, json{
                {"ok", true},
                {"storageItemId", res.item.storageItemId},
                {"targetSettlementId", res.item.settlementId},
                {"itemId", res.item.itemId},
                {"quantity", res.item.quantity},
                {"currentWeightTenths", res.currentWeightTenths},
                {"maxWeightTenths", res.maxWeightTenths},
            }.dump());
        }
        if (action == "search") {
            std::string q;
            if (!read_string(body, "query", q, "", fieldErr)) {
                return message(400, fieldErr);
            }
            const auto rows = target.storage_shed().search(selected, q);
            json matches = json::array();
            for (const auto& r : rows) {
                matches.push_back({{"storageItemId", r.storageItemId}, {"settlementId", r.settlementId},
                                   {"itemId", r.itemId}, {"quantity", r.quantity}, {"gearScore", r.gearScore}});
            }
            return json_reply(200, json{{"ok", true}, {"count", matches.size()}, {"items", matches}}.dump());
        }
        return message(400, "unknown storage action '" + action + "'");
    });
}

service::HttpResponse get_market(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    const auto steamId = caller(access, context, refusal);
    if (!steamId) {
        return refusal;
    }
    const commands::QueryArguments query(context.request);
    const std::string search = query.text("query").value_or("");
    const std::string wantedChar = query.text("character").value_or("");
    const bool mine = query.text("mine").value_or("0") == "1" || query.text("mine").value_or("") == "true";
    const std::string statusFilter = query.text("status").value_or("");
    std::size_t limit = 100;
    if (const auto limText = query.text("limit")) {
        try {
            const long v = std::stol(*limText);
            if (v > 0 && v <= 500) limit = static_cast<std::size_t>(v);
        } catch (...) {}
    }
    return in_world(services, [steamId = *steamId, search, wantedChar, mine, statusFilter, limit](world::World& target) {
        const auto& tuning = target.solo_tuning();
        json ordersJson = json::array();
        if (mine) {
            const auto account = target.store().find_account_of_steam_id(steamId);
            std::string selected;
            if (account) {
                int best = 0;
                for (const state::Character& ch : target.store().list_characters(account->personaId)) {
                    const world::Entity* e = target.find_character(ch.characterId);
                    const int score = e == nullptr ? 1 : e->owner != 0 ? 3 : 2;
                    if (wantedChar.empty() ? score > best : ch.characterId == wantedChar) {
                        selected = ch.characterId;
                        best = score;
                    }
                }
            }
            if (!selected.empty()) {
                const auto rows = target.trading_post().my_orders(
                    selected, statusFilter.empty() ? std::nullopt : std::optional<std::string_view>(statusFilter));
                for (const auto& r : rows) {
                    ordersJson.push_back(target.trading_post().order_to_json(r));
                }
            }
        } else {
            const auto rows = target.trading_post().browse_orders(search, std::nullopt, true, limit);
            for (const auto& r : rows) {
                ordersJson.push_back(target.trading_post().order_to_json(r));
            }
        }
        return json_reply(200, json{
            {"taxRate", tuning.tradingPostTaxRate},
            {"listingFeeRate", tuning.tradingPostListingFeeRate},
            {"soloMarketAutoBuyback", tuning.soloMarketAutoBuyback},
            {"count", ordersJson.size()},
            {"orders", ordersJson},
        }.dump());
    });
}

service::HttpResponse post_market(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    const auto steamId = caller(access, context, refusal);
    if (!steamId) {
        return refusal;
    }
    json body;
    std::string parseErr;
    if (!parse_json_object(context.request.body, false, body, parseErr)) {
        return message(400, parseErr);
    }
    std::string action;
    std::string wantedChar;
    if (!read_string(body, "action", action, "", parseErr) || action.empty()) {
        return message(400, parseErr.empty() ? "missing string field 'action'" : parseErr);
    }
    if (!read_string(body, "character", wantedChar, "", parseErr)) {
        return message(400, parseErr);
    }
    bool force = false;
    std::uint64_t orderId = 0;
    std::uint32_t quantity = 1;
    std::uint32_t bagSlot = 0;
    std::uint64_t unitPriceCents = 0;
    std::uint32_t durationDays = 14;
    std::uint32_t settlementId = 12;
    if (action == "auto_buyback") {
        if (!read_bool(body, "force", force, false, parseErr)) return message(400, parseErr);
    } else if (action == "buy") {
        if (!read_u64(body, "orderId", orderId, 0ULL, parseErr) ||
            !read_u32(body, "quantity", quantity, 1U, parseErr)) return message(400, parseErr);
    } else if (action == "sell") {
        if (!read_u32(body, "bagSlot", bagSlot, 0U, parseErr) ||
            !read_u32(body, "quantity", quantity, 1U, parseErr) ||
            !read_u64(body, "unitPriceCents", unitPriceCents, 0ULL, parseErr) ||
            !read_u32(body, "durationDays", durationDays, 14U, parseErr) ||
            !read_u32(body, "settlementId", settlementId, 12U, parseErr)) return message(400, parseErr);
    } else if (action == "cancel") {
        if (!read_u64(body, "orderId", orderId, 0ULL, parseErr)) return message(400, parseErr);
    }
    return in_world(services, [steamId = *steamId, wantedChar, action, force, orderId, quantity, bagSlot, unitPriceCents, durationDays, settlementId](world::World& target) -> service::HttpResponse {
        if (action == "refresh_synthetic") {
            const std::size_t seeded = target.trading_post().refresh_synthetic_market();
            return json_reply(200, json{{"ok", true}, {"seeded", seeded}}.dump());
        }
        if (action == "auto_buyback") {
            const auto res = target.trading_post().process_auto_buyback(
                wantedChar.empty() ? std::nullopt : std::optional<std::string_view>(wantedChar), force);
            return json_reply(200, json{
                {"ok", true},
                {"fulfilledOrders", res.fulfilledOrders},
                {"totalPayoutCents", res.totalPayoutCents},
                {"fulfilledOrderIds", res.fulfilledOrderIds},
            }.dump());
        }
        const auto account = target.store().find_account_of_steam_id(steamId);
        if (!account) {
            return message(404, kNoCharacter);
        }
        std::string selected;
        int best = 0;
        for (const state::Character& ch : target.store().list_characters(account->personaId)) {
            const world::Entity* e = target.find_character(ch.characterId);
            const int score = e == nullptr ? 1 : e->owner != 0 ? 3 : 2;
            if (wantedChar.empty() ? score > best : ch.characterId == wantedChar) {
                selected = ch.characterId;
                best = score;
            }
        }
        if (selected.empty()) {
            return message(404, kNoCharacter);
        }
        if (action == "buy") {
            const auto res = target.trading_post().buy_order(selected, orderId, quantity);
            if (!res.ok()) return message(400, world::market_error_text(res.error));
            return json_reply(200, json{
                {"ok", true},
                {"orderId", res.orderId},
                {"itemId", res.itemId},
                {"quantity", res.quantity},
                {"unitPriceCents", res.unitPriceCents},
                {"subtotalCents", res.subtotalCents},
                {"tradingTaxCents", res.tradingTaxCents},
                {"totalCostCents", res.totalCostCents},
                {"newBalanceCents", res.newBalanceCents},
            }.dump());
        }
        if (action == "sell") {
            const auto res = target.trading_post().place_sell_order(
                selected, bagSlot, quantity, unitPriceCents, durationDays, settlementId);
            if (!res.ok()) return message(400, world::market_error_text(res.error));
            return json_reply(200, json{
                {"ok", true},
                {"order", target.trading_post().order_to_json(res.order)},
                {"listingFeeCents", res.listingFeeCents},
                {"transactionChargePerUnitCents", res.transactionChargePerUnitCents},
                {"earningPerUnitCents", res.earningPerUnitCents},
                {"newBalanceCents", res.newBalanceCents},
            }.dump());
        }
        if (action == "cancel") {
            const auto res = target.trading_post().cancel_order(selected, orderId);
            if (!res.ok()) return message(400, world::market_error_text(res.error));
            return json_reply(200, json{
                {"ok", true},
                {"orderId", res.orderId},
                {"itemId", res.itemId},
                {"returnedQuantity", res.returnedQuantity},
                {"returnedToStorage", res.returnedToStorage},
            }.dump());
        }
        return message(400, "unknown market action '" + action + "'");
    });
}


std::filesystem::path backup_directory() {
    if (const char* env = std::getenv("SOULWARDEN_BACKUP_DIR"); env != nullptr && env[0] != '\0') {
        return std::filesystem::path(env);
    }
    return std::filesystem::path("./soulwarden-work/backups");
}

int read_snapshot_schema_version(const std::filesystem::path& path) {
    sqlite3* db = nullptr;
    if (sqlite3_open_v2(path.c_str(), &db, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK || db == nullptr) {
        if (db != nullptr) {
            sqlite3_close(db);
        }
        return 0;
    }
    int version = 0;
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db, "PRAGMA user_version;", -1, &stmt, nullptr) == SQLITE_OK && stmt != nullptr) {
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            version = sqlite3_column_int(stmt, 0);
        }
        sqlite3_finalize(stmt);
    }
    sqlite3_close(db);
    return version;
}

std::string sanitize_backup_label(const std::string& raw) {
    std::string out;
    out.reserve(32);
    for (char ch : raw) {
        if (out.size() >= 32) {
            break;
        }
        const unsigned char u = static_cast<unsigned char>(ch);
        if (std::isalnum(u) || ch == '-' || ch == '_') {
            out.push_back(static_cast<char>(std::tolower(u)));
        }
    }
    return out.empty() ? std::string("manual") : out;
}

service::HttpResponse get_backups(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    const auto steamId = caller(access, context, refusal);
    if (!steamId) {
        return refusal;
    }
    return in_world(services, [](world::World& target) {
        const std::filesystem::path dir = backup_directory();
        struct Entry {
            std::string file;
            std::uint64_t sizeBytes{0};
            std::int64_t modifiedEpochSec{0};
            int schemaVersion{0};
        };
        std::vector<Entry> rows;
        std::error_code ec;
        if (std::filesystem::is_directory(dir, ec)) {
            for (const auto& item : std::filesystem::directory_iterator(dir, ec)) {
                std::error_code itemEc;
                if (!item.is_regular_file(itemEc)) {
                    continue;
                }
                const std::string name = item.path().filename().string();
                if (name.size() < 8 || name.substr(name.size() - 8) != ".sqlite3") {
                    continue;
                }
                Entry e;
                e.file = name;
                e.sizeBytes = static_cast<std::uint64_t>(item.file_size(itemEc));
                const auto ftime = item.last_write_time(itemEc);
                if (!itemEc) {
                    const auto sctp = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
                        ftime - std::filesystem::file_time_type::clock::now() + std::chrono::system_clock::now());
                    e.modifiedEpochSec = std::chrono::duration_cast<std::chrono::seconds>(sctp.time_since_epoch()).count();
                }
                e.schemaVersion = read_snapshot_schema_version(item.path());
                rows.push_back(std::move(e));
            }
        }
        std::sort(rows.begin(), rows.end(), [](const Entry& a, const Entry& b) {
            if (a.modifiedEpochSec != b.modifiedEpochSec) {
                return a.modifiedEpochSec > b.modifiedEpochSec;
            }
            return a.file > b.file;
        });
        json list = json::array();
        for (const Entry& e : rows) {
            list.push_back({
                {"file", e.file},
                {"sizeBytes", e.sizeBytes},
                {"modifiedEpochSec", e.modifiedEpochSec},
                {"schemaVersion", e.schemaVersion},
            });
        }
        return json_reply(200, json{
            {"directory", dir.string()},
            {"schemaVersion", target.store().schema_version()},
            {"count", list.size()},
            {"backups", list},
        }.dump());
    });
}

service::HttpResponse post_backups(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    const auto steamId = caller(access, context, refusal);
    if (!steamId) {
        return refusal;
    }
    json body;
    std::string parseErr;
    if (!parse_json_object(context.request.body, true, body, parseErr)) {
        return message(400, parseErr);
    }
    std::string action;
    std::string rawLabel;
    if (!read_string(body, "action", action, "create", parseErr) ||
        !read_string(body, "label", rawLabel, "manual", parseErr)) {
        return message(400, parseErr);
    }
    if (action != "create") {
        return message(400, "unsupported backup action '" + action + "' (only 'create' is allowed online; restore requires an offline stop)");
    }
    const std::string label = sanitize_backup_label(rawLabel);
    return in_world(services, [label](world::World& target) {
        const std::filesystem::path dir = backup_directory();
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        if (ec) {
            return message(500, "failed to create backup directory: " + ec.message());
        }
        const std::time_t now = std::time(nullptr);
        std::tm tmBuf{};
        localtime_r(&now, &tmBuf);
        char stamp[32];
        std::snprintf(stamp, sizeof(stamp), "%04d%02d%02d-%02d%02d%02d",
                      tmBuf.tm_year + 1900, tmBuf.tm_mon + 1, tmBuf.tm_mday,
                      tmBuf.tm_hour, tmBuf.tm_min, tmBuf.tm_sec);
        const std::string filename = "soulwarden-" + label + "-" + stamp + ".sqlite3";
        const std::filesystem::path destPath = dir / filename;
        std::string err;
        if (!target.store().backup_to(destPath.string(), err)) {
            return message(500, "backup failed: " + err);
        }
        const std::uint64_t sizeBytes = static_cast<std::uint64_t>(std::filesystem::file_size(destPath, ec));
        return json_reply(200, json{
            {"ok", true},
            {"file", filename},
            {"path", destPath.string()},
            {"sizeBytes", sizeBytes},
            {"schemaVersion", target.store().schema_version()},
        }.dump());
    });
}

service::HttpResponse get_territory(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    const auto steamId = caller(access, context, refusal);
    if (!steamId) {
        return refusal;
    }
    const commands::QueryArguments query(context.request);
    std::optional<std::uint32_t> territoryId;
    if (const auto tStr = query.text("territoryId"); tStr && !tStr->empty()) {
        try {
            territoryId = static_cast<std::uint32_t>(std::stoul(*tStr));
        } catch (const std::exception&) {
            return message(400, "invalid territoryId query parameter");
        }
    }
    std::optional<std::string> characterId;
    if (const auto cStr = query.text("characterId"); cStr && !cStr->empty()) {
        characterId = *cStr;
    }
    return in_world(services, [steamId = *steamId, territoryId, characterId](world::World& target) {
        if (characterId.has_value() && !owns(target, steamId, *characterId)) {
            return message(404, kNoCharacter);
        }
        const std::optional<std::string_view> charView =
            characterId.has_value() ? std::optional<std::string_view>(*characterId) : std::nullopt;
        return json_reply(200, target.territory().snapshot_json(territoryId, charView).dump());
    });
}

service::HttpResponse post_territory(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    const auto steamId = caller(access, context, refusal);
    if (!steamId) {
        return refusal;
    }
    json body;
    std::string parseErr;
    if (!parse_json_object(context.request.body, false, body, parseErr)) {
        return message(400, parseErr);
    }
    std::string action;
    if (!read_string(body, "action", action, "", parseErr) || action.empty()) {
        return message(400, parseErr.empty() ? "missing 'action' field" : parseErr);
    }
    std::uint32_t tid = 0;
    std::string buffId;
    bool allSettlements = false;
    std::string preset;
    std::string stationId;
    std::uint32_t tier = 5;
    std::string characterId;
    std::uint64_t missionId = 0;
    std::uint32_t delta = 1;
    std::uint32_t territoryLevel = 0;
    std::uint32_t points = 0;
    std::uint32_t projectCrc = 0;
    if (action == "activate_buff" || action == "deactivate_buff") {
        if (!read_u32(body, "territoryId", tid, 0U, parseErr) ||
            !read_string(body, "buffId", buffId, "", parseErr) ||
            !read_bool(body, "allSettlements", allSettlements, false, parseErr)) {
            return message(400, parseErr);
        }
    } else if (action == "renew_all_buffs") {
        if (!read_u32(body, "territoryId", tid, 0U, parseErr) ||
            !read_string(body, "preset", preset, "", parseErr) ||
            !read_bool(body, "allSettlements", allSettlements, false, parseErr)) {
            return message(400, parseErr);
        }
    } else if (action == "set_station_tier") {
        if (!read_u32(body, "territoryId", tid, 0U, parseErr) ||
            !read_string(body, "stationId", stationId, "", parseErr) ||
            !read_u32(body, "tier", tier, 5U, parseErr)) {
            return message(400, parseErr);
        }
    } else if (action == "refresh_board") {
        if (!read_u32(body, "territoryId", tid, 0U, parseErr) ||
            !read_string(body, "characterId", characterId, "", parseErr)) {
            return message(400, parseErr);
        }
    } else if (action == "start_mission") {
        if (!read_string(body, "characterId", characterId, "", parseErr) ||
            !read_u32(body, "territoryId", tid, 0U, parseErr) ||
            !read_u64(body, "missionId", missionId, 0ULL, parseErr)) {
            return message(400, parseErr);
        }
    } else if (action == "progress_mission") {
        if (!read_string(body, "characterId", characterId, "", parseErr) ||
            !read_u64(body, "missionId", missionId, 0ULL, parseErr) ||
            !read_u32(body, "delta", delta, 1U, parseErr)) {
            return message(400, parseErr);
        }
    } else if (action == "complete_mission") {
        if (!read_string(body, "characterId", characterId, "", parseErr) ||
            !read_u64(body, "missionId", missionId, 0ULL, parseErr)) {
            return message(400, parseErr);
        }
    } else if (action == "set_territory_level") {
        if (!read_u32(body, "territoryId", tid, 0U, parseErr) ||
            !read_u32(body, "level", territoryLevel, 0U, parseErr)) {
            return message(400, parseErr);
        }
    } else if (action == "contribute_project") {
        if (!read_u32(body, "territoryId", tid, 0U, parseErr) ||
            !read_u32(body, "points", points, 0U, parseErr) ||
            !read_u32(body, "projectCrc", projectCrc, 0U, parseErr)) {
            return message(400, parseErr);
        }
    } else {
        return message(400, "unsupported territory action '" + action + "'");
    }
    return in_world(services, [steamId = *steamId, action, tid, buffId, allSettlements, preset, stationId, tier, characterId, missionId, delta, territoryLevel, points, projectCrc](world::World& target) {
        if (!characterId.empty() && !owns(target, steamId, characterId)) {
            return message(404, kNoCharacter);
        }
        world::TerritoryOpResult res;
        if (action == "activate_buff") {
            res = target.territory().activate_buff(tid, buffId, allSettlements);
        } else if (action == "deactivate_buff") {
            res = target.territory().deactivate_buff(tid, buffId, allSettlements);
        } else if (action == "renew_all_buffs") {
            res = target.territory().renew_all_buffs(tid, preset, allSettlements);
        } else if (action == "set_station_tier") {
            res = target.territory().set_station_tier(tid, stationId, tier);
        } else if (action == "refresh_board") {
            res = target.territory().refresh_board(tid, characterId);
        } else if (action == "start_mission") {
            res = target.territory().start_mission(characterId, tid, missionId);
        } else if (action == "progress_mission") {
            res = target.territory().progress_mission(characterId, missionId, delta);
        } else if (action == "complete_mission") {
            res = target.territory().complete_mission(characterId, missionId);
        } else if (action == "set_territory_level") {
            if (territoryLevel > world::territory_progression::kMaxTerritoryLevel) {
                res.error = world::TerritoryError::badTerritoryLevel;
            } else {
                res = target.territory().set_territory_level(tid, static_cast<std::uint8_t>(territoryLevel));
            }
        } else if (action == "contribute_project") {
            res = target.territory().contribute_project(tid, projectCrc, points);
        }

        if (!res.ok()) {
            const int status = (res.error == world::TerritoryError::storeFailed) ? 500 : 400;
            return message(status, world::territory_error_text(res.error));
        }

        json reply{
            {"ok", true},
            {"action", action},
            {"affectedCount", res.affectedCount},
            {"schemaVersion", target.store().schema_version()},
        };
        if (action == "complete_mission") {
            reply["xpAwarded"] = res.xpAwarded;
            reply["standingAwarded"] = res.standingAwarded;
            reply["coinAwarded"] = res.coinAwarded;
        }
        if (action == "set_territory_level" || action == "contribute_project") {
            const auto snap = target.territory().progression_snapshot(tid);
            reply["territoryId"] = tid;
            reply["territoryLevel"] = snap.level;
            reply["progressionPoints"] = snap.points;
            reply["nextLevelPoints"] = snap.nextLevelPoints;
            reply["activeProjectCount"] = snap.activeProjects.size();
            reply["upgradeCount"] = snap.upgrades.size();
        }
        if (res.mission.has_value()) {
            reply["mission"] = {
                {"id", res.mission->id},
                {"characterId", res.mission->characterId},
                {"territoryId", res.mission->territoryId},
                {"title", res.mission->title},
                {"category", res.mission->category},
                {"targetCount", res.mission->targetCount},
                {"currentCount", res.mission->currentCount},
                {"status", res.mission->status},
            };
        }
        return json_reply(200, reply.dump());
    });
}

json guest_row_json(const state::GuestAccountRow& row) {
    // NEVER include passwordHash in any API response.
    return {
        {"accountId", row.accountId},
        {"username", row.username},
        {"steamId", row.steamId},
        {"displayName", row.displayName},
        {"enabled", row.enabled},
        {"createdNs", row.createdNs},
        {"lastLoginNs", row.lastLoginNs},
    };
}

service::HttpResponse get_guests(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    const auto steamId = caller(access, context, refusal);
    if (!steamId) {
        return refusal;
    }
    const bool requireGuestAuth =
        services.guestAuth != nullptr && services.guestAuth->require_guest_auth(services.store);
    const auto rows = services.store.list_guest_accounts();
    json guests = json::array();
    for (const auto& row : rows) {
        guests.push_back(guest_row_json(row));
    }
    const json reply = {
        {"schemaVersion", services.store.schema_version()},
        {"requireGuestAuth", requireGuestAuth},
        {"guestCount", guests.size()},
        {"guests", std::move(guests)},
    };
    return json_reply(200, reply.dump());
}

service::HttpResponse post_guests(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    const auto steamId = caller(access, context, refusal);
    if (!steamId) {
        return refusal;
    }
    if (services.guestAuth == nullptr) {
        return json_reply(500, R"({"error":"auth_unavailable"})");
    }
    const json body = json::parse(context.request.body, nullptr, false);
    if (!body.is_object() || !body.contains("action") || !body["action"].is_string()) {
        return json_reply(400, R"({"error":"invalid_request","message":"Expected JSON object with string action."})");
    }
    const std::string action = body["action"].get<std::string>();

    if (action == "create") {
        if (!body.contains("username") || !body["username"].is_string()
            || !body.contains("password") || !body["password"].is_string()
            || (body.contains("displayName") && !body["displayName"].is_string())) {
            return json_reply(400, R"({"error":"invalid_request","message":"create requires string username, string password, and optional string displayName."})");
        }
        const std::string username = body["username"].get<std::string>();
        const std::string password = body["password"].get<std::string>();
        const std::string displayName = body.contains("displayName") && !body["displayName"].get<std::string>().empty()
                                            ? body["displayName"].get<std::string>()
                                            : username;
        if (!service::GuestAuth::is_valid_username(username)) {
            return json_reply(400, R"({"error":"invalid_username","message":"Username must be 2-32 characters matching [A-Za-z0-9._-]."})");
        }
        if (!service::GuestAuth::is_valid_password(password)) {
            return json_reply(400, R"({"error":"invalid_password","message":"Password must be at least 6 characters."})");
        }
        const std::string hash = service::GuestAuth::hash_password(password);
        const std::string guestSteamId = service::GuestAuth::generate_unique_steam_id(services.store);
        if (hash.empty() || guestSteamId.empty()) {
            return json_reply(500, R"({"error":"internal_error"})");
        }
        bool duplicate = false;
        const auto created = services.store.create_guest_account(
            username, hash, guestSteamId, displayName, service::GuestAuth::now_ns(), duplicate);
        if (duplicate) {
            return json_reply(409, R"({"error":"duplicate_username","message":"A guest account with that username already exists."})");
        }
        if (!created.has_value()) {
            return json_reply(500, R"({"error":"create_failed"})");
        }
        log::write("admin: created guest account '%s' (id=%lld, steamId=%s)",
                   created->username.c_str(),
                   static_cast<long long>(created->accountId),
                   created->steamId.c_str());
        const json reply = {{"ok", true}, {"guest", guest_row_json(*created)}};
        return json_reply(200, reply.dump());
    }

    auto resolve_account = [&]() -> std::optional<state::GuestAccountRow> {
        if (body.contains("accountId")) {
            if (!body["accountId"].is_number_integer()) {
                return std::nullopt;
            }
            return services.store.find_guest_by_id(body["accountId"].get<std::int64_t>());
        }
        if (body.contains("username")) {
            if (!body["username"].is_string()) {
                return std::nullopt;
            }
            return services.store.find_guest_by_username(body["username"].get<std::string>());
        }
        return std::nullopt;
    };

    if (action == "reset_password") {
        if ((!body.contains("accountId") && !body.contains("username"))
            || (body.contains("accountId") && !body["accountId"].is_number_integer())
            || (body.contains("username") && !body["username"].is_string())
            || !body.contains("password") || !body["password"].is_string()) {
            return json_reply(400, R"({"error":"invalid_request","message":"reset_password requires accountId or username and string password."})");
        }
        const std::string password = body["password"].get<std::string>();
        if (!service::GuestAuth::is_valid_password(password)) {
            return json_reply(400, R"({"error":"invalid_password","message":"Password must be at least 6 characters."})");
        }
        const auto target = resolve_account();
        if (!target.has_value()) {
            return json_reply(404, R"({"error":"not_found","message":"Guest account not found."})");
        }
        const std::string hash = service::GuestAuth::hash_password(password);
        if (hash.empty() || !services.store.update_guest_password(target->accountId, hash)) {
            return json_reply(500, R"({"error":"update_failed"})");
        }
        services.guestAuth->revoke_sessions_for_account(target->accountId);
        log::write("admin: reset password for guest '%s' (id=%lld) and revoked active sessions",
                   target->username.c_str(),
                   static_cast<long long>(target->accountId));
        const json reply = {{"ok", true}, {"accountId", target->accountId}};
        return json_reply(200, reply.dump());
    }

    if (action == "set_enabled") {
        if ((!body.contains("accountId") && !body.contains("username"))
            || (body.contains("accountId") && !body["accountId"].is_number_integer())
            || (body.contains("username") && !body["username"].is_string())
            || !body.contains("enabled") || !body["enabled"].is_boolean()) {
            return json_reply(400, R"({"error":"invalid_request","message":"set_enabled requires accountId or username and boolean enabled."})");
        }
        const auto target = resolve_account();
        if (!target.has_value()) {
            return json_reply(404, R"({"error":"not_found","message":"Guest account not found."})");
        }
        const bool enabled = body["enabled"].get<bool>();
        if (!services.store.update_guest_enabled(target->accountId, enabled)) {
            return json_reply(500, R"({"error":"update_failed"})");
        }
        if (!enabled) {
            services.guestAuth->revoke_sessions_for_account(target->accountId);
        }
        const auto updated = services.store.find_guest_by_id(target->accountId);
        const json reply = {{"ok", true}, {"guest", guest_row_json(updated ? *updated : *target)}};
        return json_reply(200, reply.dump());
    }

    if (action == "delete") {
        if ((!body.contains("accountId") && !body.contains("username"))
            || (body.contains("accountId") && !body["accountId"].is_number_integer())
            || (body.contains("username") && !body["username"].is_string())) {
            return json_reply(400, R"({"error":"invalid_request","message":"delete requires integer accountId or string username."})");
        }
        const auto target = resolve_account();
        if (!target.has_value()) {
            return json_reply(404, R"({"error":"not_found","message":"Guest account not found."})");
        }
        services.guestAuth->revoke_sessions_for_account(target->accountId);
        if (!services.store.delete_guest_account(target->accountId)) {
            return json_reply(500, R"({"error":"delete_failed"})");
        }
        log::write("admin: deleted guest '%s' (id=%lld)",
                   target->username.c_str(),
                   static_cast<long long>(target->accountId));
        const json reply = {{"ok", true}, {"deletedAccountId", target->accountId}};
        return json_reply(200, reply.dump());
    }

    if (action == "set_require_guest_auth") {
        if (!body.contains("requireGuestAuth") || !body["requireGuestAuth"].is_boolean()) {
            return json_reply(400, R"({"error":"invalid_request","message":"set_require_guest_auth requires boolean requireGuestAuth."})");
        }
        const bool required = body["requireGuestAuth"].get<bool>();
        if (!services.guestAuth->set_require_guest_auth(services.store, required)) {
            return json_reply(500, R"({"error":"update_failed"})");
        }
        log::write("admin: set requireGuestAuth=%s", required ? "true" : "false");
        const json reply = {{"ok", true}, {"requireGuestAuth", required}};
        return json_reply(200, reply.dump());
    }

    return json_reply(400, R"({"error":"invalid_action","message":"Unknown guest admin action."})");
}


// Phase 5E: shrine / inn discovery, Azoth, and fast-travel quotes and travels.
json travel_quote_json(const world::TravelQuote& q) {
    return json{
        {"ok", q.ok()},
        {"error", world::travel_network_error_text(q.error)},
        {"destination", q.destination},
        {"destinationKind", q.destinationKind},
        {"destinationName", q.destinationName},
        {"destinationDiscovered", q.destinationDiscovered},
        {"originInSettlement", q.originInSettlement},
        {"originNearShrine", q.originNearShrine},
        {"originShrine", q.originShrine},
        {"originOk", q.originOk},
        {"alive", q.alive},
        {"inCombat", q.inCombat},
        {"distance", q.distance},
        {"load", q.load},
        {"baseCost", q.baseCost},
        {"distanceCost", q.distanceCost},
        {"loadCost", q.loadCost},
        {"multiplier", q.multiplier},
        {"cost", q.cost},
        {"free", q.free},
        {"azoth", q.azoth},
        {"azothCap", q.azothCap},
    };
}

json travel_network_json(world::World& target, const std::string& characterId) {
    world::TravelNetwork& network = target.travel_network();
    json discovered = json::array();
    const gamedata::TravelPlaces* places = target.options().travelPlaces;
    for (const state::DiscoveredPlaceRow& row : network.list_discovered(characterId)) {
        json entry{{"placeId", row.placeId}, {"kind", row.kind}, {"discoveredAtNs", row.discoveredAtNs}};
        if (places != nullptr) {
            if (const gamedata::TravelPlace* place = places->find(row.placeId); place != nullptr) {
                entry["name"] = place->name;
                entry["territory"] = place->territory;
            }
        }
        discovered.push_back(std::move(entry));
    }
    const world::Entity* entity = target.find_character(characterId);
    const world::SoloTuning& tuning = target.solo_tuning();
    return json{
        {"characterId", characterId},
        {"inWorld", entity != nullptr},
        {"azoth", network.azoth(characterId)},
        {"azothCap", network.azoth_cap()},
        {"discoveredPlaces", std::move(discovered)},
        {"totalPlaces", places != nullptr && places->loaded() ? places->places().size() : 0},
        {"tuning",
         {{"freeFastTravelAndRespec", tuning.freeFastTravelAndRespec},
          {"fastTravelBaseAzoth", tuning.fastTravelBaseAzoth},
          {"fastTravelAzothPer100m", tuning.fastTravelAzothPer100m},
          {"fastTravelAzothPer10Load", tuning.fastTravelAzothPer10Load},
          {"fastTravelCostMultiplier", tuning.fastTravelCostMultiplier},
          {"shrineDiscoveryRadius", tuning.shrineDiscoveryRadius},
          {"requireDiscoveredDestination", tuning.requireDiscoveredDestination}}},
        {"clientMapFastTravelRequest", "not captured: server-side fast travel is driven by this route"},
    };
}

service::HttpResponse get_mutators(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    if (!caller(access, context, refusal)) {
        return refusal;
    }
    return in_world(services, [](world::World& target) { return json_reply(200, target.mutators().to_json().dump()); });
}

service::HttpResponse post_mutators(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    if (!caller(access, context, refusal)) {
        return refusal;
    }
    const json body = json::parse(context.request.body.empty() ? "{}" : context.request.body, nullptr, false);
    if (body.is_discarded() || !body.is_object()) {
        return message(400, "body must be a JSON object");
    }
    return in_world(services, [body](world::World& target) {
        std::string error;
        if (!target.mutators().apply(body, error)) {
            return message(400, error);
        }
        return json_reply(200, target.mutators().to_json().dump());
    });
}

service::HttpResponse get_travel_network(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    const auto steamId = caller(access, context, refusal);
    if (!steamId) {
        return refusal;
    }
    const commands::QueryArguments query(context.request);
    const std::string wanted = query.text("characterId").value_or(query.text("character").value_or(""));
    const std::string destination = query.text("destination").value_or("");
    const bool ignoreOrigin = query.text("ignoreOrigin").value_or("") == "true" || query.text("ignoreOrigin").value_or("") == "1";
    return in_world(services, [=](world::World& target) -> service::HttpResponse {
        const auto characterId = stage_b_character(target, wanted);
        if (!characterId) {
            return message(wanted.empty() ? 400 : 404, wanted.empty() ? "give characterId=ID" : kNoCharacter);
        }
        json reply = travel_network_json(target, *characterId);
        if (!destination.empty()) {
            reply["quote"] = travel_quote_json(target.travel_network().quote(*characterId, destination, ignoreOrigin));
        }
        return json_reply(200, reply.dump());
    });
}

service::HttpResponse post_travel_network(const Services& services, const AdminAccess& access, const RouteContext& context) {
    service::HttpResponse refusal;
    const auto steamId = caller(access, context, refusal);
    if (!steamId) {
        return refusal;
    }
    json body;
    std::string parseErr;
    if (!parse_json_object(context.request.body, false, body, parseErr)) {
        return message(400, parseErr);
    }
    const std::string wanted = body.contains("characterId") && body["characterId"].is_string()
                                   ? body["characterId"].get<std::string>()
                                   : std::string{};
    const std::string action = body.contains("action") && body["action"].is_string() ? body["action"].get<std::string>() : std::string{};
    const std::string place = body.contains("placeId") && body["placeId"].is_string()
                                  ? body["placeId"].get<std::string>()
                                  : (body.contains("destination") && body["destination"].is_string()
                                         ? body["destination"].get<std::string>()
                                         : std::string{});
    const bool preview = body.contains("preview") && body["preview"].is_boolean() && body["preview"].get<bool>();
    const bool ignoreOrigin = body.contains("ignoreOrigin") && body["ignoreOrigin"].is_boolean() && body["ignoreOrigin"].get<bool>();
    const bool hasAmount = body.contains("amount") && body["amount"].is_number_integer() && body["amount"].get<std::int64_t>() >= 0;
    const std::uint64_t amount = hasAmount ? body["amount"].get<std::uint64_t>() : 0;
    return in_world(services, [=](world::World& target) -> service::HttpResponse {
        const auto characterId = stage_b_character(target, wanted);
        if (!characterId) {
            return message(wanted.empty() ? 400 : 404, wanted.empty() ? "give characterId" : kNoCharacter);
        }
        world::TravelNetwork& network = target.travel_network();
        json extra = json::object();
        if (action == "discover") {
            if (place.empty()) {
                return message(400, "give placeId");
            }
            if (!network.discover(*characterId, place)) {
                return message(404, "no travel place with this id, or the database did not take it");
            }
        } else if (action == "undiscover") {
            if (place.empty()) {
                return message(400, "give placeId");
            }
            if (!network.undiscover(*characterId, place)) {
                return message(500, "the database did not take the change");
            }
        } else if (action == "discoverAll") {
            const int added = network.discover_all(*characterId);
            if (added < 0) {
                return message(500, "no travel places, or the database did not take the change");
            }
            extra["discoveredNow"] = added;
        } else if (action == "fastTravel") {
            if (place.empty()) {
                return message(400, "give destination");
            }
            if (preview) {
                extra["preview"] = true;
                extra["quote"] = travel_quote_json(network.quote(*characterId, place, ignoreOrigin));
            } else {
                const world::FastTravelResult res = network.fast_travel(*characterId, place, ignoreOrigin);
                extra["preview"] = false;
                extra["traveled"] = res.traveled;
                extra["azothSpent"] = res.azothSpent;
                extra["quote"] = travel_quote_json(res.quote);
                if (!res.ok()) {
                    json reply = travel_network_json(target, *characterId);
                    reply.update(extra);
                    return json_reply(409, reply.dump());
                }
            }
        } else if (action == "setAzoth") {
            if (!hasAmount) {
                return message(400, "give amount (0 to the Azoth cap)");
            }
            if (amount > network.azoth_cap()) {
                return message(400, "amount is above the Azoth cap");
            }
            if (!network.set_azoth(*characterId, amount)) {
                return message(500, "the Azoth balance was not written");
            }
        } else {
            return message(400, "unknown action (expected discover, undiscover, discoverAll, fastTravel, setAzoth)");
        }
        json reply = travel_network_json(target, *characterId);
        reply.update(extra);
        return json_reply(200, reply.dump());
    });
}

} // namespace

void register_admin_routes(Router& router, const Services& services, const AdminAccess& access) {
    const auto bind = [&services, &access](service::HttpResponse (*handler)(const Services&, const AdminAccess&, const RouteContext&)) {
        return [&services, &access, handler](const RouteContext& context) { return handler(services, access, context); };
    };
    router.add("GET", "", "/admin/v1/state", kAdminStateRoute, bind(show_state));
    router.add("POST", "", "/admin/v1/commands", "admin.commands", bind(run_command));
    router.add("GET", "", "/admin/v1/catalog/items", kAdminCatalogRoute, bind(search_items));
    router.add("GET", "", "/admin/v1/catalog/creatures", kAdminCreatureCatalogRoute, bind(search_creatures));
    router.add("GET", "", "/admin/v1/catalog/places", kAdminPlaceCatalogRoute, bind(list_places));
    router.add("GET", "", "/admin/v1/catalog/presets", kAdminPresetCatalogRoute, bind(list_presets));
    router.add("GET", "", "/admin/v1/catalog/backstories", "admin.catalog_backstories", bind(list_backstories));
    router.add("GET", "", "/admin/v1/catalog/quest-support", "admin.catalog_quest_support", bind(list_quest_support));
    router.add("GET", "", "/admin/v1/characters/{character}/lore", "admin.character_lore", bind(get_character_lore));
    router.add("GET", "", "/admin/v1/catalog/encounters", "admin.catalog_encounters", bind(list_encounters));
    router.add("GET", "", "/admin/v1/tuning", "admin.tuning_get", bind(get_tuning));
    router.add("POST", "", "/admin/v1/tuning", "admin.tuning_set", bind(set_tuning));
    router.add("GET", "", "/admin/v1/exchange/catalog", "admin.exchange_catalog", bind(exchange_catalog));
    router.add("POST", "", "/admin/v1/exchange/buy", "admin.exchange_buy", bind(exchange_buy));
    router.add("GET", "", "/admin/v1/housing", "admin.housing_get", bind(get_housing));
    router.add("POST", "", "/admin/v1/housing", "admin.housing_post", bind(post_housing));
    router.add("GET", "", "/admin/v1/rested", "admin.rested_get", bind(get_rested));
    router.add("POST", "", "/admin/v1/rested", "admin.rested_post", bind(post_rested));
    router.add("GET", "", "/admin/v1/transmog", "admin.transmog_get", bind(get_transmog));
    router.add("POST", "", "/admin/v1/transmog", "admin.transmog_post", bind(post_transmog));
    router.add("GET", "", "/admin/v1/mounts", "admin.mounts_get", bind(get_mounts));
    router.add("POST", "", "/admin/v1/mounts", "admin.mounts_post", bind(post_mounts));
    router.add("GET", "", "/admin/v1/breaches", "admin.breaches_get", bind(get_breaches));
    router.add("POST", "", "/admin/v1/breaches", "admin.breaches_post", bind(post_breaches));
    router.add("GET", "", "/admin/v1/invasions", "admin.invasions_get", bind(get_invasions));
    router.add("POST", "", "/admin/v1/invasions", "admin.invasions_post", bind(post_invasions));
    router.add("GET", "", "/admin/v1/seasons", "admin.seasons_get", bind(get_seasons));
    router.add("POST", "", "/admin/v1/seasons", "admin.seasons_post", bind(post_seasons));
    router.add("POST", "", "/admin/v1/quests", "admin.quests_post", bind(post_quests));
    router.add("GET", "", "/admin/v1/leaderboards", "admin.leaderboards_get", bind(get_leaderboards));
    router.add("POST", "", "/admin/v1/leaderboards", "admin.leaderboards_post", bind(post_leaderboards));
    router.add("GET", "stats-service.amazongames.com", "/leaderboards", "stats.leaderboards_root",
               [services](const RouteContext& context) { return stats_service_leaderboards(services, context); });
    router.add("GET", "stats-service.amazongames.com", "/leaderboards/*", "stats.leaderboards_get",
               [services](const RouteContext& context) { return stats_service_leaderboards(services, context); });
    router.add("POST", "stats-service.amazongames.com", "/leaderboards/*", "stats.leaderboards_post",
               [services](const RouteContext& context) { return stats_service_leaderboards(services, context); });
    router.add("GET", "", "/admin/v1/music", "admin.music_get", bind(get_music));
    router.add("POST", "", "/admin/v1/music", "admin.music_post", bind(post_music));
    router.add("GET", "", "/admin/v1/mail", "admin.mail_get", bind(get_mail));
    router.add("POST", "", "/admin/v1/mail", "admin.mail_post", bind(post_mail));
    router.add("GET", "", "/admin/v1/travel-network", "admin.travel_network_get", bind(get_travel_network));
    router.add("GET", "", "/admin/v1/mutators", "admin.mutators_get", bind(get_mutators));
    router.add("POST", "", "/admin/v1/mutators", "admin.mutators_post", bind(post_mutators));
    router.add("POST", "", "/admin/v1/travel-network", "admin.travel_network_post", bind(post_travel_network));
    router.add("GET", "", "/admin/v1/salvage-repair", "admin.salvage_repair_get", bind(get_salvage_repair));
    router.add("POST", "", "/admin/v1/salvage-repair", "admin.salvage_repair_post", bind(post_salvage_repair));
    router.add("GET", "", "/admin/v1/fishing", "admin.fishing_get", bind(get_fishing));
    router.add("POST", "", "/admin/v1/fishing", "admin.fishing_post", bind(post_fishing));
    router.add("GET", "", "/admin/v1/storage", "admin.storage_get", bind(get_storage));
    router.add("POST", "", "/admin/v1/storage", "admin.storage_post", bind(post_storage));
    router.add("GET", "", "/admin/v1/market", "admin.market_get", bind(get_market));
    router.add("POST", "", "/admin/v1/market", "admin.market_post", bind(post_market));
    router.add("GET", "", "/admin/v1/backups", "admin.backups_get", bind(get_backups));
    router.add("POST", "", "/admin/v1/backups", "admin.backups_post", bind(post_backups));
    router.add("GET", "", "/admin/v1/territory", "admin.territory_get", bind(get_territory));
    router.add("POST", "", "/admin/v1/territory", "admin.territory_post", bind(post_territory));
    router.add("GET", "", "/admin/v1/guests", "admin.guests_get", bind(get_guests));
    router.add("POST", "", "/admin/v1/guests", "admin.guests_post", bind(post_guests));
    router.add("GET", "", "/admin/v1/endgame", "admin.endgame_get", bind(get_endgame));
    router.add("POST", "", "/admin/v1/endgame", "admin.endgame_post", bind(post_endgame));
}

} // namespace soulwarden::backend::server::http
