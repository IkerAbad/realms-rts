#include "sim/ai.hpp"

#include <algorithm>
#include <cstdlib>
#include <limits>
#include <optional>
#include <utility>

#include "sim/combat.hpp"
#include "sim/fire.hpp"
#include "sim/climb.hpp"
#include "sim/formation.hpp"
#include "sim/garrison.hpp"
#include "sim/market.hpp"
#include "sim/state_hash.hpp"

namespace realms::sim {

namespace {

// Integer scale of the combat estimates (fractions of health per tick).
constexpr std::int64_t kScale = 1'000'000;
constexpr std::int64_t kScoreScale = 1'000;

std::int32_t chebyshev(TileCoord a, TileCoord b) noexcept {
    return std::max(std::abs(a.x - b.x), std::abs(a.y - b.y));
}

bool affordable(const Stock& stock, const Stock& cost) noexcept {
    for (std::size_t r = 0; r < kResourceCount; ++r) {
        if (stock[r] < cost[r]) {
            return false;
        }
    }
    return true;
}

void spend(Stock& stock, const Stock& cost) noexcept {
    for (std::size_t r = 0; r < kResourceCount; ++r) {
        stock[r] -= cost[r];
    }
}

std::vector<std::uint32_t> ids(const std::vector<entt::entity>& es) {
    std::vector<std::uint32_t> out;
    out.reserve(es.size());
    for (const entt::entity e : es) {
        out.push_back(entt::to_integral(e));
    }
    return out;
}

std::optional<TileCoord> nearest(const std::vector<TileCoord>& targets, TileCoord from) {
    std::optional<TileCoord> best;
    std::int32_t best_d = std::numeric_limits<std::int32_t>::max();
    for (const TileCoord t : targets) {
        const std::int32_t d = octile_distance(from, t);
        if (d < best_d) {
            best_d = d;
            best = t;
        }
    }
    return best;
}

// A seen unit: the AI only uses what a player sees on screen (type, health, position,
// whether it is fighting).
struct UnitSeen {
    entt::entity entity = entt::null;
    TileCoord tile;
    UnitTypeId type = 0;
    std::int32_t hp = 0;
    bool armed = false;          // attacks on its own (not a villager)
    bool carrier = false;        // baggage (pack mule, cart): you can see what it is
    entt::entity target = entt::null;
    bool attack_move = false;
    // Only for one's own units (a player sees their health bars): what is left of their
    // rations and ammunition, as a % of what they can carry (the lower of the two).
    std::int32_t supply_percent = kPercent;
    bool needs_rations = false;
    bool needs_ammo = false;
};

std::int64_t cost_sum(const Stock& cost) noexcept {
    std::int64_t sum = 0;
    for (const std::int32_t c : cost) {
        sum += c;
    }
    return sum;
}

// Damage per tick of a against b, as a fraction of b's health (scale kScale).
std::int64_t kill_rate(const UnitType& a, const UnitType& b) noexcept {
    const CombatStats& t = b.combat;
    const std::int64_t dmg = hit_damage(a.combat, kPercent, t.armor_melee, t.armor_pierce, t.armor_class);
    return dmg * kScale / (static_cast<std::int64_t>(std::max(a.combat.reload_ticks, 1)) * std::max(t.hp, 1));
}

// Damage per tick of a against a building, as a fraction of its health (scale kScale).
// What a unit does per tick to a building, as a fraction of its health (scale
// kScale). Siege: damage. Everyone else: fire, which brings down wood but not stone.
// Vital buildings weigh more: their fall decides the match.
constexpr std::int64_t kVitalWeight = 4;
std::int64_t demolish_rate(const UnitType& a, const BuildingType& b) noexcept {
    std::int64_t per_hit = 0;
    if (a.combat.undermine && b.material == Material::Stone) {
        per_hit = a.combat.attack_melee;  // mine: no armour
    } else if (a.combat.siege) {
        per_hit = hit_damage(a.combat, kPercent, b.armor_melee, b.armor_pierce, b.armor_class);
    } else if (b.material == Material::Wood) {
        per_hit = a.combat.ignite;
    }
    const std::int64_t rate =
        per_hit * kScale / (static_cast<std::int64_t>(std::max(a.combat.reload_ticks, 1)) * std::max(b.hp, 1));
    return b.vital ? rate * kVitalWeight : rate;
}

// Estimated strength of a unit: health times damage per tick (scale kScoreScale).
std::int64_t strength(const UnitType& u, std::int32_t hp) noexcept {
    const std::int64_t attack = u.combat.attack_melee + u.combat.attack_pierce;
    return static_cast<std::int64_t>(hp) * attack * kScoreScale / std::max(u.combat.reload_ticks, 1);
}

// Own baggage: where it is, what it carries and whether it is stopped with no route.
struct CarrierView {
    entt::entity entity = entt::null;
    TileCoord tile;
    Stock load{};
    bool idle = false;
    std::optional<TileCoord> goal;  // destination of its current movement
};

// --- Perception ---------------------------------------------------------------------
// What the AI player knows about the world, rebuilt at every decision. It is the only
// place that decides what the AI sees: with fog of war, it is filtered here with the
// same visibility a human player has (neither advantage nor disadvantage).
struct AiView {
    bool has_anything = false;
    TileCoord base;
    std::optional<entt::entity> town_center;  // the one that produces villagers
    std::int32_t town_center_queue = 0;
    std::vector<entt::entity> workers;
    std::vector<entt::entity> idle_workers;
    std::array<std::int32_t, kResourceCount> gatherers{};
    std::vector<entt::entity> army;
    std::vector<entt::entity> idle_army;
    std::optional<entt::entity> barracks;      // cuartel propio (terminado o no)
    bool barracks_complete = false;
    std::int32_t barracks_queue = 0;
    bool house_in_progress = false;
    bool farm_in_progress = false;
    std::vector<std::pair<entt::entity, std::int32_t>> unfinished;  // edificio en obra, constructores
    std::vector<std::pair<Footprint, std::uint8_t>> dropoffs;       // huella, recursos que acepta
    std::uint8_t dropoff_building = 0;         // one bit per resource: a store of that type is under construction
    std::vector<TileCoord> threats;            // enemies near the base
    std::vector<TileCoord> enemy_buildings;
    std::vector<TileCoord> enemy_units;
    bool threatened = false;
    std::vector<UnitSeen> soldiers;  // own army with its combat state
    std::vector<UnitSeen> enemies;   // all enemy units
    std::vector<BuildingTypeId> enemy_building_types;
    std::vector<entt::entity> enemy_building_entities;
    std::vector<std::int32_t> own_type_count;  // own buildings by type (also under construction)
    // Own buildings that produce (finished and in use) with their queue.
    std::vector<std::pair<entt::entity, std::int32_t>> trainers;
    std::vector<entt::entity> own_fires;  // edificios propios en llamas
    std::vector<std::pair<Footprint, entt::entity>> supply_sources;  // own buildings that resupply (in use)
    std::vector<TileCoord> camps;          // own camps (also under construction)
    std::optional<entt::entity> camp;      // el primer campamento propio terminado
    std::vector<CarrierView> carriers;     // bagaje propio
    // Estimate of the enemy army under fog: what was seen and what is remembered, by type, in
    // thousandths of a unit. Without fog it is not used (everything is in sight).
    bool use_estimate = false;
    std::vector<std::int64_t> enemy_estimate_milli;
};

constexpr std::int64_t kMilliUnit = 1000;

// One decision of a player: what they know, what they can spend and the orders they give.
// The modules share the budget: what one spends, the next one no longer has.
struct Decision {
    const entt::registry& registry;
    const EconomySystem& economy;
    const PassGrid& grid;
    const AiParams& params;
    const SupplyParams& supply;
    const AiProfile& profile;
    AiPlayerState& ai;
    Tick tick;
    std::vector<Command>& out;
    const PlayerState& ps;
    AiView v;
    Stock budget{};
    std::int32_t population = 0;
    const VisionSystem* vision = nullptr;  // fog of war; null = sees everything
    const MarketSystem* market = nullptr;  // market prices; null = no trade

    [[nodiscard]] PlayerId me() const noexcept { return ai.player; }
    [[nodiscard]] const EconomyCatalog& catalog() const noexcept { return economy.catalog(); }

    [[nodiscard]] Command order(CommandType type) const {
        Command c;
        c.tick = tick;
        c.player = me();
        c.type = type;
        return c;
    }

    // Site for a building near a point: growing rings of origins; the footprint plus
    // gap tiles around it must be free (it leaves corridors).
    [[nodiscard]] std::optional<TileCoord> site_near(TileCoord center, BuildingTypeId type) const {
        const std::int32_t size = catalog().buildings[type].size;
        const std::int32_t gap = profile.build_gap_tiles;
        const TileCoord want{center.x - size / 2, center.y - size / 2};
        for (std::int32_t r = 0; r <= profile.build_search_radius_tiles; ++r) {
            for (std::int32_t y = want.y - r; y <= want.y + r; ++y) {
                for (std::int32_t x = want.x - r; x <= want.x + r; ++x) {
                    if (chebyshev({x, y}, want) != r) {
                        continue;
                    }
                    if (economy.can_place(registry, grid, size + 2 * gap, {x - gap, y - gap})) {
                        return TileCoord{x, y};
                    }
                }
            }
        }
        return std::nullopt;
    }

    // Builders: idle ones first; if there are not enough, gatherers (the last on the list).
    std::vector<entt::entity> take_builders(std::int32_t count) {
        std::vector<entt::entity> chosen;
        while (std::cmp_less(chosen.size(), count) && !v.idle_workers.empty()) {
            chosen.push_back(v.idle_workers.back());
            v.idle_workers.pop_back();
        }
        for (auto it = v.workers.rbegin(); it != v.workers.rend() && std::cmp_less(chosen.size(), count); ++it) {
            if (std::ranges::find(chosen, *it) == chosen.end() &&
                registry.get<Worker>(*it).task != WorkerTask::Build) {
                chosen.push_back(*it);
            }
        }
        return chosen;
    }

    bool place(BuildingTypeId type, TileCoord near) {
        const BuildingType& bt = catalog().buildings[type];
        if (!affordable(budget, bt.cost) || !economy.meets_requirements(registry, me(), type)) {
            return false;
        }
        const auto site = site_near(near, type);
        const auto builders = take_builders(profile.builders);
        if (!site || builders.empty()) {
            return false;
        }
        Command c = order(CommandType::Place);
        c.kind = type;
        c.target = *site;
        c.units = ids(builders);
        out.push_back(std::move(c));
        spend(budget, bt.cost);
        return true;
    }
};

// Fills d.v. Returns false if the player has nothing left (defeated).
bool perceive(Decision& d) {
    AiView& v = d.v;
    const entt::registry& registry = d.registry;
    const AiParams& params = d.params;
    const PlayerId me = d.me();

    // Edificios.
    const auto buildings = registry.view<const Building, const Footprint, const Owner>();
    std::optional<TileCoord> first_building;
    for (const entt::entity e : buildings) {
        const Building& b = buildings.get<const Building>(e);
        const Footprint& f = buildings.get<const Footprint>(e);
        if (buildings.get<const Owner>(e).player != me) {
            // With fog, the enemies come from what is remembered (below), as for a human.
            if (d.vision == nullptr || !d.vision->enabled()) {
                v.enemy_buildings.push_back(center_of(f));
                v.enemy_building_types.push_back(b.type);
                v.enemy_building_entities.push_back(e);
            }
            continue;
        }
        if (v.own_type_count.empty()) {
            v.own_type_count.assign(d.catalog().buildings.size(), 0);
        }
        ++v.own_type_count[b.type];
        if (registry.all_of<Fire>(e)) {
            v.own_fires.push_back(e);
        }
        v.has_anything = true;
        if (!first_building) {
            first_building = center_of(f);
        }
        const BuildingType& bt = d.catalog().buildings[b.type];
        const bool trains_workers = std::ranges::find(bt.trains, params.worker_type) != bt.trains.end();
        const ProductionQueue* q = registry.try_get<ProductionQueue>(e);
        if (q != nullptr && b.working() && !trains_workers) {
            v.trainers.emplace_back(e, static_cast<std::int32_t>(q->items.size()));
        }
        if (trains_workers && !v.town_center && b.complete) {
            v.town_center = e;
            v.town_center_queue = q != nullptr ? static_cast<std::int32_t>(q->items.size()) : 0;
        }
        if (b.type == params.barracks && !v.barracks) {
            v.barracks = e;
            v.barracks_complete = b.complete;
            v.barracks_queue = q != nullptr ? static_cast<std::int32_t>(q->items.size()) : 0;
        }
        if (!b.complete) {
            v.unfinished.emplace_back(e, 0);
            v.house_in_progress = v.house_in_progress || b.type == params.house;
            v.farm_in_progress = v.farm_in_progress || b.type == params.farm;
            for (std::size_t r = 0; r < kResourceCount; ++r) {
                if (b.type == params.dropoff[r]) {
                    v.dropoff_building = static_cast<std::uint8_t>(v.dropoff_building | (1U << r));
                }
            }
        }
        if (bt.accepts != 0) {
            v.dropoffs.emplace_back(f, bt.accepts);
        }
        if (bt.supplies && b.working()) {
            v.supply_sources.emplace_back(f, e);
        }
        if (bt.store_capacity > 0) {
            v.camps.push_back(center_of(f));
            if (b.working() && !v.camp) {
                v.camp = e;
            }
        }
    }

    // Remembered enemy buildings (the last thing seen of each one).
    if (d.vision != nullptr && d.vision->enabled()) {
        for (const RememberedBuilding& m : d.vision->memory(me)) {
            v.enemy_buildings.push_back(center_of(m.footprint));
            v.enemy_building_types.push_back(m.type);
            v.enemy_building_entities.push_back(m.entity);
        }
    }

    // Unidades.
    const auto units = registry.view<const Unit, const Position, const Owner>();
    std::optional<TileCoord> first_unit;
    for (const entt::entity e : units) {
        const TileCoord t = tile_of(units.get<const Position>(e));
        UnitSeen seen;
        seen.entity = e;
        seen.tile = t;
        seen.type = units.get<const Unit>(e).type;
        const Health* health = registry.try_get<Health>(e);
        seen.hp = health != nullptr ? health->hp : 0;
        seen.armed = registry.try_get<Worker>(e) == nullptr && d.catalog().units[seen.type].combat.auto_attack;
        seen.carrier = d.catalog().units[seen.type].convoy_capacity > 0;
        if (units.get<const Owner>(e).player != me) {
            if (d.vision == nullptr || d.vision->sees_unit(registry, me, e)) {
                v.enemy_units.push_back(t);
                v.enemies.push_back(seen);
            }
            continue;
        }
        v.has_anything = true;
        if (!first_unit) {
            first_unit = t;
        }
        const MoveGoal* goal = registry.try_get<MoveGoal>(e);
        const bool still = goal == nullptr || goal->arrived;
        if (const Worker* w = registry.try_get<Worker>(e)) {
            v.workers.push_back(e);
            if (w->task == WorkerTask::Idle && still && !registry.all_of<Extinguisher>(e)) {
                v.idle_workers.push_back(e);
            } else if (w->task == WorkerTask::Gather || w->task == WorkerTask::Deliver) {
                ++v.gatherers[resource_index(w->gather_kind)];
            } else if (w->task == WorkerTask::Build) {
                for (auto& [b, n] : v.unfinished) {
                    n += b == w->building ? 1 : 0;
                }
            }
            continue;
        }
        if (const Carrier* cr = registry.try_get<Carrier>(e)) {
            // Baggage is not army: it is not sent to fight.
            CarrierView cv{e, t, cr->load, cr->task == ConvoyTask::Idle, std::nullopt};
            if (goal != nullptr && !goal->arrived) {
                cv.goal = goal->tile;
            }
            v.carriers.push_back(cv);
            continue;
        }
        v.army.push_back(e);
        const Combatant* c = registry.try_get<Combatant>(e);
        if (c != nullptr) {
            seen.target = c->target;
            seen.attack_move = c->attack_move;
        }
        if (const Supply* sp = registry.try_get<Supply>(e)) {
            const SupplyStats& st = d.catalog().units[seen.type].supply;
            if (st.rations > 0) {
                seen.supply_percent = std::min(seen.supply_percent, sp->rations * kPercent / st.rations);
                seen.needs_rations = sp->rations < st.rations;
            }
            if (st.ammo > 0) {
                seen.supply_percent = std::min(seen.supply_percent, sp->ammo * kPercent / st.ammo);
                seen.needs_ammo = sp->ammo < st.ammo;
            }
        }
        v.soldiers.push_back(seen);
        if (still && (c == nullptr || (c->target == entt::null && !c->attack_move))) {
            v.idle_army.push_back(e);
        }
    }
    if (!v.has_anything) {
        return false;
    }
    v.base = v.town_center ? center_of(registry.get<Footprint>(*v.town_center))
                           : (first_building ? *first_building : *first_unit);
    for (const TileCoord t : v.enemy_units) {
        if (chebyshev(t, v.base) <= d.profile.defend_radius_tiles) {
            v.threats.push_back(t);
        }
    }
    v.threatened = !v.threats.empty();
    return true;
}

// Is a type armed (attacks on its own and is not a villager)? Same as UnitSeen::armed.
bool armed_type(const UnitType& u) noexcept {
    return !u.worker && u.combat.auto_attack;
}

// Estimated armed enemy strength: with fog, what was seen and remembered; otherwise, what is visible.
std::int64_t enemy_armed_strength(const Decision& d) {
    const auto& types = d.catalog().units;
    std::int64_t total = 0;
    if (d.v.use_estimate) {
        for (std::size_t t = 0; t < d.v.enemy_estimate_milli.size(); ++t) {
            if (armed_type(types[t])) {
                total += strength(types[t], types[t].combat.hp) * d.v.enemy_estimate_milli[t] / kMilliUnit;
            }
        }
        return total;
    }
    for (const UnitSeen& e : d.v.enemies) {
        total += e.armed ? strength(types[e.type], e.hp) : 0;
    }
    return total;
}

// --- Modules --------------------------------------------------------------------

// The idle army goes out after nearby enemies; the villagers next to them take
// refuge in the base (the other modules do not reassign them while the threat lasts).
void defend(Decision& d) {
    AiView& v = d.v;
    if (!v.threatened) {
        return;
    }
    if (!v.idle_army.empty()) {
        Command c = d.order(CommandType::AttackMove);
        c.target = *nearest(v.threats, v.base);
        c.units = ids(v.idle_army);
        d.out.push_back(std::move(c));
        v.idle_army.clear();
    }
    std::vector<entt::entity> flee;
    for (const entt::entity w : v.workers) {
        const TileCoord t = tile_of(d.registry.get<Position>(w));
        const auto enemy = nearest(v.threats, t);
        if (enemy && chebyshev(*enemy, t) <= d.profile.flee_enemy_tiles && chebyshev(t, v.base) > d.profile.safe_base_tiles) {
            flee.push_back(w);
        }
    }
    if (!flee.empty()) {
        Command c = d.order(CommandType::Move);
        c.target = v.base;
        c.units = ids(flee);
        d.out.push_back(std::move(c));
    }
}

// Villagers up to the target, one at a time.
void villagers(Decision& d) {
    const AiView& v = d.v;
    if (!v.town_center || v.town_center_queue >= d.profile.villager_queue || !std::cmp_less(v.workers.size(), d.profile.villager_target) ||
        d.population >= d.ps.population_cap) {
        return;
    }
    const Stock& cost = d.catalog().units[d.params.worker_type].cost;
    if (affordable(d.budget, cost)) {
        Command c = d.order(CommandType::Train);
        c.object = entt::to_integral(*v.town_center);
        c.kind = d.params.worker_type;
        d.out.push_back(std::move(c));
        spend(d.budget, cost);
        ++d.population;
    }
}

// A house before running out of room.
void houses(Decision& d) {
    if (!d.v.house_in_progress && d.ps.population_cap < d.economy.params().max_population &&
        d.ps.population_cap - d.population <= d.profile.house_margin) {
        d.place(d.params.house, d.v.base);
    }
}

// Barracks once there is a certain number of villagers.
void barracks(Decision& d) {
    if (!d.v.barracks && std::cmp_greater_equal(d.v.workers.size(), d.profile.barracks_at_villagers)) {
        d.place(d.params.barracks, d.v.base);
    }
}

// Natural food runs out. As many farms as the desired food gatherers need,
// counting the workable food nodes near the base.
void farms(Decision& d) {
    const AiView& v = d.v;
    const auto food = resource_index(Resource::Food);
    if (v.threatened || v.farm_in_progress || d.profile.gather_percent[food] <= 0) {
        return;
    }
    std::int32_t food_near = 0;
    const auto nodes = d.registry.view<const ResourceNode, const Footprint>();
    for (const entt::entity e : nodes) {
        if (nodes.get<const ResourceNode>(e).kind == Resource::Food &&
            EconomySystem::can_gather(d.registry, e, d.me()) &&
            chebyshev(nodes.get<const Footprint>(e).origin, v.base) <= d.profile.dropoff_distance_tiles) {
            ++food_near;
        }
    }
    const auto wanted_gatherers =
        d.profile.gather_percent[food] * static_cast<std::int32_t>(v.workers.size()) / kPercent;
    const std::int32_t per_farm = std::max(d.profile.gatherers_per_farm, 1);
    const std::int32_t wanted_farms = (wanted_gatherers + d.profile.gatherers_per_farm - 1) / per_farm;
    if (food_near < wanted_farms) {
        d.place(d.params.farm, v.base);
    }
}

// Stores next to distant resources that are already worked: one new one per decision.
void dropoffs(Decision& d) {
    const AiView& v = d.v;
    if (v.threatened) {
        return;
    }
    for (std::size_t r = 0; r < kResourceCount; ++r) {
        if (v.gatherers[r] < d.profile.dropoff_min_gatherers || (v.dropoff_building & (1U << r)) != 0) {
            continue;
        }
        // The node of that resource nearest to the base.
        std::optional<TileCoord> node;
        std::int32_t best = std::numeric_limits<std::int32_t>::max();
        const auto nodes = d.registry.view<const ResourceNode, const Footprint>();
        for (const entt::entity e : nodes) {
            const Footprint& f = nodes.get<const Footprint>(e);
            if (resource_index(nodes.get<const ResourceNode>(e).kind) == r) {
                const std::int32_t dist = octile_distance(v.base, f.origin);
                if (dist < best) {
                    best = dist;
                    node = f.origin;
                }
            }
        }
        if (!node) {
            continue;
        }
        const bool served = std::ranges::any_of(v.dropoffs, [&](const auto& dp) {
            return (dp.second & (1U << r)) != 0 &&
                   chebyshev(center_of(dp.first), *node) <= d.profile.dropoff_distance_tiles;
        });
        if (!served) {
            d.place(d.params.dropoff[r], *node);
            return;
        }
    }
}

// Obras sin constructores suficientes.
void builders(Decision& d) {
    AiView& v = d.v;
    for (const auto& [b, n] : v.unfinished) {
        const std::int32_t missing = d.profile.builders - n;
        if (missing <= 0 || v.idle_workers.empty()) {
            continue;
        }
        std::vector<entt::entity> chosen;
        while (std::cmp_less(chosen.size(), missing) && !v.idle_workers.empty()) {
            chosen.push_back(v.idle_workers.back());
            v.idle_workers.pop_back();
        }
        Command c = d.order(CommandType::Build);
        c.object = entt::to_integral(b);
        c.units = ids(chosen);
        d.out.push_back(std::move(c));
    }
}

// Idle villagers to the resource with the largest shortfall against the desired split, to the
// nearest node of that resource (the economy spreads them if it is full).
void gather(Decision& d) {
    AiView& v = d.v;
    if (v.threatened) {
        return;
    }
    // Only resources left on the map (berries run out).
    std::array<bool, kResourceCount> available{};
    const auto all_nodes = d.registry.view<const ResourceNode>();
    for (const entt::entity e : all_nodes) {
        if (EconomySystem::can_gather(d.registry, e, d.me())) {
            available[resource_index(all_nodes.get<const ResourceNode>(e).kind)] = true;
        }
    }
    const auto total = static_cast<std::int32_t>(v.workers.size());
    for (const entt::entity w : v.idle_workers) {
        std::size_t pick = 0;
        std::int32_t worst = std::numeric_limits<std::int32_t>::max();
        for (std::size_t r = 0; r < kResourceCount; ++r) {
            // Signed shortfall: how many it is missing (in hundredths) for its percentage.
            const std::int32_t have = v.gatherers[r] * kPercent;
            const std::int32_t want = d.profile.gather_percent[r] * total;
            const std::int32_t surplus = have - want;
            if (d.profile.gather_percent[r] > 0 && available[r] && surplus < worst) {
                worst = surplus;
                pick = r;
            }
        }
        const TileCoord from = tile_of(d.registry.get<Position>(w));
        std::optional<entt::entity> node;
        std::int32_t best = std::numeric_limits<std::int32_t>::max();
        const auto nodes = d.registry.view<const ResourceNode, const Footprint>();
        for (const entt::entity e : nodes) {
            if (resource_index(nodes.get<const ResourceNode>(e).kind) == pick &&
                EconomySystem::can_gather(d.registry, e, d.me())) {
                const std::int32_t dist = octile_distance(from, nodes.get<const Footprint>(e).origin);
                if (dist < best) {
                    best = dist;
                    node = e;
                }
            }
        }
        if (!node) {
            continue;
        }
        Command c = d.order(CommandType::Gather);
        c.object = entt::to_integral(*node);
        c.units = {entt::to_integral(w)};
        d.out.push_back(std::move(c));
        ++v.gatherers[pick];
    }
}

// The barracks trains in a cycle while there is room: the next one in the cycle that
// can be paid for.
void army(Decision& d) {
    const AiView& v = d.v;
    const auto& cycle = d.profile.army;
    if (!v.barracks || !v.barracks_complete || v.barracks_queue >= d.profile.barracks_queue || cycle.empty() ||
        d.population >= d.ps.population_cap) {
        return;
    }
    const auto n = static_cast<std::int32_t>(cycle.size());
    for (std::int32_t k = 0; k < n; ++k) {
        const UnitTypeId type = cycle[static_cast<std::size_t>((d.ai.army_cycle + k) % n)];
        const Stock& cost = d.catalog().units[type].cost;
        if (affordable(d.budget, cost)) {
            Command c = d.order(CommandType::Train);
            c.object = entt::to_integral(*v.barracks);
            c.kind = type;
            d.out.push_back(std::move(c));
            spend(d.budget, cost);
            d.ai.army_cycle = (d.ai.army_cycle + k + 1) % n;
            return;
        }
    }
}

// With enough idle troops at home, attack-move against the nearest enemy building
// (or unit, if it has no buildings left). Each wave, larger.
void attack(Decision& d) {
    const AiView& v = d.v;
    if (v.threatened || !std::cmp_greater_equal(v.idle_army.size(), d.ai.wave_size)) {
        return;
    }
    auto target = nearest(v.enemy_buildings, v.base);
    if (!target) {
        target = nearest(v.enemy_units, v.base);
    }
    if (target) {
        Command c = d.order(CommandType::AttackMove);
        c.target = *target;
        c.units = ids(v.idle_army);
        d.out.push_back(std::move(c));
        d.ai.wave_size += d.profile.wave_growth;
        ++d.ai.waves_sent;
    }
}

// Trains the type in the cycle that does best against what the enemy has, per unit
// of cost. Against an army: how much of it it kills per tick against how much of it gets killed.
// With no armed enemy units: whatever brings down their buildings soonest (finishing off). Everything
// comes from the damage formula and the data; with nothing enemy in sight, it follows the
// cycle like the army module.
void army_counter(Decision& d) {
    const AiView& v = d.v;
    const auto& cycle = d.profile.army;
    if (cycle.empty() || d.population >= d.ps.population_cap) {
        return;
    }
    // Own building in use that trains type u and has room in its queue.
    const auto trainer_for = [&](UnitTypeId u) -> std::optional<entt::entity> {
        for (const auto& [b, queue] : v.trainers) {
            const auto& trains = d.catalog().buildings[d.registry.get<Building>(b).type].trains;
            if (queue < d.profile.barracks_queue && std::ranges::find(trains, u) != trains.end()) {
                return b;
            }
        }
        return std::nullopt;
    };
    if (std::ranges::none_of(cycle, [&](UnitTypeId u) { return trainer_for(u).has_value(); })) {
        return;
    }
    bool enemy_armed = std::ranges::any_of(v.enemies, &UnitSeen::armed);
    if (v.use_estimate) {
        for (std::size_t t = 0; t < v.enemy_estimate_milli.size(); ++t) {
            enemy_armed = enemy_armed || (v.enemy_estimate_milli[t] > 0 && armed_type(d.catalog().units[t]));
        }
    }
    if (std::cmp_less(v.workers.size(), d.profile.army_min_villagers)) {
        std::int64_t own = 0;
        for (const UnitSeen& s : v.soldiers) {
            own += strength(d.catalog().units[s.type], s.hp);
        }
        const std::int64_t enemy = enemy_armed_strength(d);
        const bool guard_short = v.use_estimate && std::cmp_less(v.soldiers.size(), d.profile.fog_guard_army);
        if (own >= enemy && !guard_short) {
            return;  // economy first
        }
    }
    if (!enemy_armed && v.enemy_building_types.empty()) {
        if (v.barracks && v.barracks_complete && v.barracks_queue < d.profile.barracks_queue) {
            army(d);
        }
        return;
    }
    const auto& types = d.catalog().units;
    const auto& buildings = d.catalog().buildings;
    // Against an army, it trains the best it can pay for right now. With no enemy
    // army there is no hurry: it saves for the best (the ram against stone) instead
    // of spending on troops that bring nothing down, as long as it is gathering what
    // it lacks to pay for it; otherwise it would never get there and it trains the best affordable.
    std::optional<UnitTypeId> best;          // among all
    std::int64_t best_score = -1;
    std::optional<UnitTypeId> best_now;      // among the ones affordable now
    std::int64_t best_now_score = -1;
    for (const UnitTypeId u : cycle) {
        if (!trainer_for(u)) {
            continue;
        }
        std::int64_t offense = 0;
        std::int64_t threat = 0;
        if (enemy_armed && v.use_estimate) {
            // With fog: against what was seen and remembered.
            for (std::size_t t = 0; t < v.enemy_estimate_milli.size(); ++t) {
                const std::int64_t m = v.enemy_estimate_milli[t];
                offense += kill_rate(types[u], types[t]) * m / kMilliUnit;
                threat += armed_type(types[t]) ? kill_rate(types[t], types[u]) * m / kMilliUnit : 0;
            }
        } else if (enemy_armed) {
            for (const UnitSeen& e : v.enemies) {
                offense += kill_rate(types[u], types[e.type]);
                threat += e.armed ? kill_rate(types[e.type], types[u]) : 0;
            }
        } else {
            for (const BuildingTypeId b : v.enemy_building_types) {
                offense += demolish_rate(types[u], buildings[b]);
            }
        }
        const std::int64_t score =
            offense * kScoreScale / (threat + 1) * kScoreScale / std::max<std::int64_t>(cost_sum(types[u].cost), 1);
        if (score > best_score) {
            best_score = score;
            best = u;
        }
        if (affordable(d.budget, types[u].cost) && score > best_now_score) {
            best_now_score = score;
            best_now = u;
        }
    }
    std::optional<UnitTypeId> pick = best_now;
    if (!enemy_armed && best && best != best_now) {
        // Will it be able to pay for the best? Only if it gathers each resource it lacks.
        bool reachable = true;
        for (std::size_t r = 0; r < kResourceCount; ++r) {
            reachable = reachable && (d.budget[r] >= types[*best].cost[r] || v.gatherers[r] > 0);
        }
        if (reachable) {
            return;  // ahorra
        }
    }
    if (!pick) {
        return;
    }
    Command c = d.order(CommandType::Train);
    c.object = entt::to_integral(*trainer_for(*pick));
    c.kind = *pick;
    d.out.push_back(std::move(c));
    spend(d.budget, types[*pick].cost);
}

// Siege workshop as soon as its requirements are met (place checks them).
void workshop(Decision& d) {
    const AiView& v = d.v;
    if (!d.params.workshop || v.threatened || v.own_type_count.empty() || v.own_type_count[*d.params.workshop] > 0) {
        return;
    }
    d.place(*d.params.workshop, v.base);
}

// Villagers to put out their own burning buildings: the nearest ones that are not
// already putting out a fire, up to extinguishers_per_fire per building.
void extinguish(Decision& d) {
    AiView& v = d.v;
    // During a threat nobody is sent near the enemies (those fleeing
    // keep fleeing): only fires and villagers far from them.
    const auto near_threat = [&](TileCoord t) {
        return std::ranges::any_of(v.threats, [&](TileCoord e) { return chebyshev(e, t) <= d.profile.flee_enemy_tiles; });
    };
    std::vector<entt::entity> assigned;  // in this decision (the order has not been applied yet)
    for (const entt::entity fire : v.own_fires) {
        const TileCoord at = center_of(d.registry.get<Footprint>(fire));
        if (near_threat(at)) {
            continue;
        }
        std::int32_t already = 0;
        for (const entt::entity w : v.workers) {
            const Extinguisher* x = d.registry.try_get<Extinguisher>(w);
            already += x != nullptr && x->building == fire ? 1 : 0;
        }
        std::vector<std::pair<std::int32_t, entt::entity>> candidates;  // distancia, aldeano
        for (const entt::entity w : v.workers) {
            const TileCoord t = tile_of(d.registry.get<Position>(w));
            if (!d.registry.all_of<Extinguisher>(w) && d.registry.get<Worker>(w).task != WorkerTask::Build &&
                std::ranges::find(assigned, w) == assigned.end() && !near_threat(t)) {
                candidates.emplace_back(octile_distance(t, at), w);
            }
        }
        std::ranges::sort(candidates, [](const auto& a, const auto& b) {
            return a.first != b.first ? a.first < b.first : entt::to_integral(a.second) < entt::to_integral(b.second);
        });
        Command c = d.order(CommandType::Extinguish);
        c.object = entt::to_integral(fire);
        for (std::size_t i = 0; i < candidates.size() && already < d.profile.extinguishers_per_fire; ++i) {
            c.units.push_back(entt::to_integral(candidates[i].second));
            assigned.push_back(candidates[i].second);
            ++already;
        }
        if (!c.units.empty()) {
            d.out.push_back(std::move(c));
        }
    }
    // They are no longer idle for the next modules.
    std::erase_if(v.idle_workers, [&](entt::entity w) { return std::ranges::find(assigned, w) != assigned.end(); });
}

// Raid: with raid_group idle units of the raid type at home, they go after
// unescorted enemy baggage (cutting convoys) or, if there is none, to
// burn the nearest enemy wooden building with no armed enemies near it (the
// defenceless; the fortified is left for the siege).
void raid(Decision& d) {
    AiView& v = d.v;
    if (!d.profile.raid_unit || v.threatened) {
        return;
    }
    std::vector<std::uint32_t> riders;
    for (const entt::entity e : v.idle_army) {
        if (d.registry.get<Unit>(e).type == *d.profile.raid_unit &&
            chebyshev(tile_of(d.registry.get<Position>(e)), v.base) <= d.profile.defend_radius_tiles) {
            riders.push_back(entt::to_integral(e));
        }
    }
    if (riders.empty() || std::cmp_less(riders.size(), d.profile.raid_group)) {
        return;
    }
    const auto guarded = [&](TileCoord at) {
        return std::ranges::any_of(v.enemies, [&](const UnitSeen& e) {
            return e.armed && chebyshev(e.tile, at) <= d.profile.raid_safe_radius_tiles;
        });
    };
    std::optional<entt::entity> target;
    std::int32_t best = std::numeric_limits<std::int32_t>::max();
    // First, cut convoys: unescorted enemy baggage (without it, their army on
    // campaign runs out of rations and ammunition).
    for (const UnitSeen& e : v.enemies) {
        const std::int32_t dist = octile_distance(v.base, e.tile);
        if (e.carrier && !guarded(e.tile) && dist < best) {
            best = dist;
            target = e.entity;
        }
    }
    for (std::size_t i = 0; i < v.enemy_buildings.size() && !target; ++i) {
        if (d.catalog().buildings[v.enemy_building_types[i]].material != Material::Wood) {
            continue;
        }
        const TileCoord at = v.enemy_buildings[i];
        const std::int32_t dist = octile_distance(v.base, at);
        if (!guarded(at) && dist < best) {
            best = dist;
            target = v.enemy_building_entities[i];
        }
    }
    if (!target) {
        return;
    }
    std::erase_if(v.idle_army, [&](entt::entity e) {
        return std::ranges::find(riders, entt::to_integral(e)) != riders.end();
    });
    Command c = d.order(CommandType::Attack);
    c.object = entt::to_integral(*target);
    c.units = std::move(riders);
    d.out.push_back(std::move(c));
}

// Resupply: each unit that is not fighting and has fallen below resupply_percent
// of rations or ammunition goes back to the nearest own building that resupplies; one that is
// already within its reach waits there to be filled while the store can pay for it. Both
// stop being idle for the next modules (they are not sent to attack
// with an empty pouch). Those fighting keep fighting.
void resupply(Decision& d) {
    AiView& v = d.v;
    if ((v.supply_sources.empty() && v.carriers.empty() && !d.supply.forage) || d.profile.resupply_percent <= 0) {
        return;
    }
    const std::int32_t reach = d.supply.resupply_radius_tiles;
    std::vector<entt::entity> busy;
    std::vector<std::pair<TileCoord, std::vector<std::uint32_t>>> going;  // destino, unidades
    std::vector<std::uint32_t> halt;  // already within reach: no need to get to the door
    for (const UnitSeen& s : v.soldiers) {
        if (s.supply_percent >= kPercent || s.target != entt::null) {
            continue;
        }
        // The nearest source that can give it something: a building (the camp's store pays
        // or, if it is not a camp, the player's; an empty camp does not count) or
        // a loaded baggage unit.
        const Stock& ammo_cost = d.catalog().units[s.type].supply.ammo_cost;
        const auto can_give = [&](const Stock& pays) {
            return (s.needs_rations && affordable(pays, d.supply.ration_cost)) ||
                   (s.needs_ammo && affordable(pays, ammo_cost));
        };
        std::int32_t best_d = std::numeric_limits<std::int32_t>::max();
        TileCoord best_at;
        for (const auto& [f, e] : v.supply_sources) {
            const SupplyStore* store = d.registry.try_get<SupplyStore>(e);
            const std::int32_t dist = chebyshev(clamp_to(f, s.tile), s.tile);
            if (dist < best_d && can_give(store != nullptr ? store->stock : d.ps.stock)) {
                best_d = dist;
                best_at = center_of(f);
            }
        }
        for (const CarrierView& c : v.carriers) {
            const std::int32_t dist = chebyshev(c.tile, s.tile);
            if (dist < best_d && can_give(c.load)) {
                best_d = dist;
                best_at = c.tile;
            }
        }
        // Pillage (C2): an undefended enemy farm nearby also gives rations.
        bool pillage = false;
        if (d.supply.forage && s.needs_rations) {
            for (std::size_t i = 0; i < v.enemy_buildings.size(); ++i) {
                if (d.catalog().buildings[v.enemy_building_types[i]].farm_food <= 0) {
                    continue;
                }
                const TileCoord at = v.enemy_buildings[i];
                const std::int32_t dist = chebyshev(at, s.tile);
                const auto guarded = [&](const UnitSeen& e) {
                    return e.armed && chebyshev(e.tile, at) <= d.profile.pillage_guard_tiles;
                };
                if (dist < best_d && std::ranges::none_of(v.enemies, guarded)) {
                    best_d = dist;
                    best_at = at;
                    pillage = true;
                }
            }
        }
        if (best_d == std::numeric_limits<std::int32_t>::max()) {
            continue;  // nobody can give it anything now
        }
        if (best_d <= (pillage ? d.supply.forage_reach_tiles : reach)) {
            busy.push_back(s.entity);  // it is resupplying: let it finish
            // If it was heading there, it stops here: at the store's door it would get in the way of the
            // villagers delivering.
            const MoveGoal* g = d.registry.try_get<MoveGoal>(s.entity);
            if (g != nullptr && !g->arrived && chebyshev(g->tile, best_at) <= reach) {
                halt.push_back(entt::to_integral(s.entity));
            }
            continue;
        }
        if (s.supply_percent >= d.profile.resupply_percent) {
            continue;
        }
        busy.push_back(s.entity);
        const MoveGoal* g = d.registry.try_get<MoveGoal>(s.entity);
        if (g != nullptr && !g->arrived && chebyshev(g->tile, best_at) <= reach) {
            continue;  // already heading there
        }
        auto it = std::ranges::find(going, best_at, &std::pair<TileCoord, std::vector<std::uint32_t>>::first);
        if (it == going.end()) {
            going.emplace_back(best_at, std::vector<std::uint32_t>{});
            it = going.end() - 1;
        }
        it->second.push_back(entt::to_integral(s.entity));
    }
    for (auto& [at, units] : going) {
        Command c = d.order(CommandType::Move);
        c.target = at;
        c.units = std::move(units);
        d.out.push_back(std::move(c));
    }
    if (!halt.empty()) {
        Command c = d.order(CommandType::Stop);
        c.units = std::move(halt);
        d.out.push_back(std::move(c));
    }
    std::erase_if(v.idle_army, [&](entt::entity e) { return std::ranges::find(busy, e) != busy.end(); });
}

// Target of the attacks: the nearest vital enemy building (its fall decides the
// match); if none is known, the nearest enemy building; otherwise, the unit.
std::optional<TileCoord> attack_target(const Decision& d) {
    const AiView& v = d.v;
    std::vector<TileCoord> vital;
    for (std::size_t i = 0; i < v.enemy_buildings.size(); ++i) {
        if (d.catalog().buildings[v.enemy_building_types[i]].vital) {
            vital.push_back(v.enemy_buildings[i]);
        }
    }
    auto target = nearest(vital, v.base);
    if (!target) {
        std::vector<TileCoord> worth;  // a road is nobody's target
        for (std::size_t i = 0; i < v.enemy_buildings.size(); ++i) {
            if (d.catalog().buildings[v.enemy_building_types[i]].road_speed_percent <= 0) {
                worth.push_back(v.enemy_buildings[i]);
            }
        }
        target = nearest(worth, v.base);
    }
    if (!target) {
        target = nearest(v.enemy_units, v.base);
    }
    return target;
}

// Centre of the army on campaign: the troops fighting or advancing to attack far from
// the base.
std::optional<TileCoord> field_center(const Decision& d) {
    std::int64_t sx = 0;
    std::int64_t sy = 0;
    std::int64_t n = 0;
    for (const UnitSeen& s : d.v.soldiers) {
        if ((s.target != entt::null || s.attack_move) && chebyshev(s.tile, d.v.base) > d.profile.defend_radius_tiles) {
            sx += s.tile.x;
            sy += s.tile.y;
            ++n;
        }
    }
    if (n == 0) {
        return std::nullopt;
    }
    return TileCoord{static_cast<std::int32_t>(sx / n), static_cast<std::int32_t>(sy / n)};
}

// Point k tiles from `from` on the line towards `to` (`to`, if it is closer).
TileCoord toward(TileCoord from, TileCoord to, std::int32_t k) {
    const std::int32_t span = chebyshev(from, to);
    if (span <= k) {
        return to;
    }
    return {from.x + (to.x - from.x) * k / span, from.y + (to.y - from.y) * k / span};
}

std::int32_t stock_total(const Stock& s) {
    std::int32_t sum = 0;
    for (const std::int32_t v : s) {
        sum += v;
    }
    return sum;
}

// Logistics. The baggage follows the army: it keeps convoy_carriers units when
// it has an army to attack with; one carrying less than half a load goes back home to
// load; a loaded one goes baggage_offset_tiles behind the army on campaign (towards
// the base) or, with no campaign, waits at home. With camp_distance_tiles > 0, also, if the
// target is further than that from every supply source, a camp
// camp_offset_tiles from it and the baggage on a convoy route towards it.
void logistics(Decision& d) {
    AiView& v = d.v;
    if (!d.params.carrier) {
        return;
    }
    const UnitTypeId carrier = *d.params.carrier;
    const std::int32_t capacity = d.catalog().units[carrier].convoy_capacity;
    // Baggage only with the army already on campaign and the village complete: at the town centre
    // it would take turns away from the villagers, and slowing the economy costs more than what
    // the baggage brings (measured: with the village half built, logistics hurt).
    const bool campaigning = field_center(d).has_value();
    const bool village_done = std::cmp_greater_equal(v.workers.size(), d.profile.villager_target);
    const Stock& cost = d.catalog().units[carrier].cost;
    if (campaigning && village_done && std::cmp_less(v.carriers.size(), d.profile.convoy_carriers) && v.town_center &&
        v.town_center_queue < d.profile.villager_queue && d.population < d.ps.population_cap &&
        affordable(d.budget, cost)) {
        Command c = d.order(CommandType::Train);
        c.object = entt::to_integral(*v.town_center);
        c.kind = carrier;
        d.out.push_back(std::move(c));
        spend(d.budget, cost);
        ++v.town_center_queue;
    }

    // Campamento (opcional).
    const auto target = attack_target(d);
    if (d.params.camp && d.profile.camp_distance_tiles > 0 && target) {
        std::int32_t nearest_source = std::numeric_limits<std::int32_t>::max();
        for (const auto& [f, e] : v.supply_sources) {
            nearest_source = std::min(nearest_source, chebyshev(clamp_to(f, *target), *target));
        }
        for (const TileCoord c : v.camps) {
            nearest_source = std::min(nearest_source, chebyshev(c, *target));
        }
        // Only when its army on campaign is already next to the target (it holds the
        // ground): a camp with no troops in front is firewood for the enemy (measured).
        const auto front = field_center(d);
        if (nearest_source > d.profile.camp_distance_tiles && !v.threatened && front &&
            chebyshev(*front, *target) <= d.profile.siege_front_tiles &&
            chebyshev(*target, v.base) > d.profile.camp_offset_tiles) {
            d.place(*d.params.camp, toward(*target, v.base, d.profile.camp_offset_tiles));
        }
    }
    // Siege: assemble engines at the camp with what the convoys have brought.
    if (v.camp && d.params.siege_engine) {
        const UnitTypeId engine = *d.params.siege_engine;
        std::int32_t engines = 0;
        for (const UnitSeen& s : v.soldiers) {
            engines += s.type == engine ? 1 : 0;
        }
        const ProductionQueue* q = d.registry.try_get<ProductionQueue>(*v.camp);
        const SupplyStore* store = d.registry.try_get<SupplyStore>(*v.camp);
        const auto& trains = d.catalog().buildings[d.registry.get<Building>(*v.camp).type].trains;
        if (q != nullptr && q->items.empty() && store != nullptr && engines < d.profile.siege_engines &&
            std::ranges::find(trains, engine) != trains.end() &&
            affordable(store->stock, d.catalog().units[engine].cost) && d.population < d.ps.population_cap) {
            Command c = d.order(CommandType::Train);
            c.object = entt::to_integral(*v.camp);
            c.kind = engine;
            d.out.push_back(std::move(c));
        }
    }

    // Home building that resupplies nearest to a point (to load).
    const auto nearest_home = [&](TileCoord t) -> std::optional<entt::entity> {
        std::optional<entt::entity> best;
        std::int32_t best_d = std::numeric_limits<std::int32_t>::max();
        for (const auto& [f, e] : v.supply_sources) {
            const std::int32_t dist = chebyshev(clamp_to(f, t), t);
            if (!d.registry.all_of<SupplyStore>(e) && dist < best_d) {
                best_d = dist;
                best = e;
            }
        }
        return best;
    };
    const auto field = field_center(d);
    std::vector<std::pair<entt::entity, std::vector<std::uint32_t>>> loads;  // edificio, bagaje
    std::vector<std::uint32_t> to_camp;
    std::vector<std::uint32_t> follow;
    std::vector<std::uint32_t> home;
    const TileCoord rear = field ? toward(*field, v.base, d.profile.baggage_offset_tiles) : v.base;
    constexpr std::int32_t kSlackTiles = 3;  // not reordered for less than this
    for (const CarrierView& c : v.carriers) {
        if (!c.idle) {
            continue;  // loading or on a convoy route
        }
        if (v.camp) {
            to_camp.push_back(entt::to_integral(c.entity));
            continue;
        }
        if (stock_total(c.load) * 2 < capacity) {
            if (const auto b = nearest_home(c.tile)) {
                auto it = std::ranges::find(loads, *b, &std::pair<entt::entity, std::vector<std::uint32_t>>::first);
                if (it == loads.end()) {
                    loads.emplace_back(*b, std::vector<std::uint32_t>{});
                    it = loads.end() - 1;
                }
                it->second.push_back(entt::to_integral(c.entity));
            }
            continue;
        }
        const TileCoord want = field ? rear : v.base;
        const TileCoord going = c.goal ? *c.goal : c.tile;
        if (chebyshev(going, want) > (field ? kSlackTiles : d.profile.defend_radius_tiles / 2)) {
            (field ? follow : home).push_back(entt::to_integral(c.entity));
        }
    }
    for (auto& [b, units] : loads) {
        Command c = d.order(CommandType::Convoy);
        c.object = entt::to_integral(b);
        c.units = std::move(units);
        d.out.push_back(std::move(c));
    }
    if (!to_camp.empty()) {
        Command c = d.order(CommandType::Convoy);
        c.object = entt::to_integral(*v.camp);
        c.units = std::move(to_camp);
        d.out.push_back(std::move(c));
    }
    for (auto* group : {&follow, &home}) {
        if (!group->empty()) {
            Command c = d.order(CommandType::Move);
            c.target = group == &follow ? rear : v.base;
            c.units = std::move(*group);
            d.out.push_back(std::move(c));
        }
    }
}

// Exploration (only with fog of war). While it knows no vital enemy building,
// it keeps scouts explorers: idle units (those of raid_unit first)
// that go, one after another, to unexplored points of a grid of explore_step_tiles
// tiles: first towards the point symmetric to its base about the centre of the map
// (where a player would look for it) and without straying too far from where they are. The explorer that
// reaches its point, or sees it already explored, gets the next one; on finding the enemy, it becomes a troop again.
constexpr std::int32_t kScoutNearWeight = 1;
constexpr std::int32_t kScoutMirrorWeight = 2;

// Continuous exploration (D2): with the enemy located, each explorer goes to the point of the
// ring of patrol_radius_tiles around their vital base that is not seen now, the one
// nearest to it; that way it is known where their army moves.
void patrol(Decision& d) {
    AiView& v = d.v;
    std::optional<TileCoord> center;
    for (std::size_t i = 0; i < v.enemy_buildings.size() && !center; ++i) {
        if (d.catalog().buildings[v.enemy_building_types[i]].vital) {
            center = v.enemy_buildings[i];
        }
    }
    if (!center) {
        return;
    }
    const std::int32_t r = d.profile.patrol_radius_tiles;
    const PassGrid& grid = d.grid;
    for (std::size_t i = 0; i < d.ai.scouts.size(); ++i) {
        const entt::entity s = d.ai.scouts[i];
        std::erase(v.idle_army, s);
        const TileCoord at = tile_of(d.registry.get<Position>(s));
        const MoveGoal* g = d.registry.try_get<MoveGoal>(s);
        TileCoord& target = d.ai.scout_targets[i];
        if (target.x >= 0 && g != nullptr && !g->arrived) {
            continue;  // de camino
        }
        std::optional<TileCoord> best;
        std::int32_t best_d = std::numeric_limits<std::int32_t>::max();
        // Eight points of the ring, in a fixed order.
        constexpr std::array<std::array<std::int32_t, 2>, 8> kRing{
            {{1, 0}, {1, 1}, {0, 1}, {-1, 1}, {-1, 0}, {-1, -1}, {0, -1}, {1, -1}}};
        for (const auto& [dx, dy] : kRing) {
            const TileCoord t{std::clamp(center->x + dx * r, 0, grid.width() - 1),
                              std::clamp(center->y + dy * r, 0, grid.height() - 1)};
            if (!grid.passable(t) || grid.component(t) != grid.component(at) || t == target ||
                d.vision->sees_footprint(d.me(), Footprint{t, 1})) {
                continue;
            }
            const std::int32_t dist = octile_distance(at, t);
            if (dist < best_d) {
                best_d = dist;
                best = t;
            }
        }
        if (best) {
            target = *best;
            Command c = d.order(CommandType::Move);
            c.target = *best;
            c.units = {entt::to_integral(s)};
            d.out.push_back(std::move(c));
        }
    }
}

void explore(Decision& d) {
    AiView& v = d.v;
    std::vector<entt::entity>& scouts = d.ai.scouts;
    std::vector<TileCoord>& targets = d.ai.scout_targets;
    // Out with the fallen or those that are no longer theirs.
    for (std::size_t i = scouts.size(); i-- > 0;) {
        const entt::entity e = scouts[i];
        if (!d.registry.valid(e) || !d.registry.all_of<Unit, Owner>(e) || d.registry.get<Owner>(e).player != d.me()) {
            scouts.erase(scouts.begin() + static_cast<std::ptrdiff_t>(i));
            targets.erase(targets.begin() + static_cast<std::ptrdiff_t>(i));
        }
    }
    bool enemy_known = false;
    for (const BuildingTypeId t : v.enemy_building_types) {
        enemy_known = enemy_known || d.catalog().buildings[t].vital;
    }
    if (d.vision == nullptr || !d.vision->enabled() || (enemy_known && d.profile.patrol_radius_tiles <= 0)) {
        scouts.clear();  // it already knows where to attack: they become troops again
        targets.clear();
        return;
    }
    // New explorers up to scouts: those of the raid type first.
    for (const bool prefer_raider : {true, false}) {
        for (auto it = v.idle_army.begin(); it != v.idle_army.end() && std::cmp_less(scouts.size(), d.profile.scouts);) {
            const UnitTypeId type = d.registry.get<Unit>(*it).type;
            if (prefer_raider && (!d.profile.raid_unit || type != *d.profile.raid_unit)) {
                ++it;
                continue;
            }
            scouts.push_back(*it);
            targets.push_back({-1, -1});
            it = v.idle_army.erase(it);
        }
    }
    if (enemy_known) {
        patrol(d);  // continuous exploration: watch what is not seen around the enemy
        return;
    }
    const std::int32_t step = std::max(d.profile.explore_step_tiles, 1);
    const PassGrid& grid = d.grid;
    const TileCoord mirror{grid.width() - 1 - v.base.x, grid.height() - 1 - v.base.y};
    for (std::size_t i = 0; i < scouts.size(); ++i) {
        const entt::entity s = scouts[i];
        std::erase(v.idle_army, s);
        const TileCoord at = tile_of(d.registry.get<Position>(s));
        const MoveGoal* g = d.registry.try_get<MoveGoal>(s);
        TileCoord& target = targets[i];
        const bool has_target = target.x >= 0;
        if (has_target && g != nullptr && !g->arrived && !d.vision->explored(d.me(), target)) {
            continue;  // heading for a point not seen yet
        }
        if (has_target && !d.vision->explored(d.me(), target)) {
            // It arrived (or stopped) without seeing it: hidden by trees or hills, or unreachable.
            d.ai.explore_done.push_back(target);
        }
        std::optional<TileCoord> best;
        std::int32_t best_d = std::numeric_limits<std::int32_t>::max();
        for (std::int32_t y = step / 2; y < grid.height(); y += step) {
            for (std::int32_t x = step / 2; x < grid.width(); x += step) {
                const TileCoord t{x, y};
                if (d.vision->explored(d.me(), t) || !grid.passable(t) ||
                    grid.component(t) != grid.component(at) ||
                    std::ranges::find(d.ai.explore_done, t) != d.ai.explore_done.end()) {
                    continue;
                }
                // First towards where a player would look for it: the point symmetric to its base
                // about the centre of the map; without straying too far from where it is.
                const std::int32_t score =
                    kScoutNearWeight * octile_distance(at, t) + kScoutMirrorWeight * octile_distance(mirror, t);
                if (score < best_d) {
                    best_d = score;
                    best = t;
                }
            }
        }
        target = best.value_or(TileCoord{-1, -1});
        if (best) {
            Command c = d.order(CommandType::Move);
            c.target = *best;
            c.units = {entt::to_integral(s)};
            d.out.push_back(std::move(c));
        }
    }
}

// Attack in force, with retreat. First, if the army on campaign is losing its
// battle (local strength below retreat_ratio_percent % of the enemy's), it goes
// home. If not, and the total strength exceeds attack_ratio_percent % of the known
// enemy's, the idle troops attack the nearest vital enemy building (its fall
// decides the match) or, if none is known, the nearest building.
void attack_strength(Decision& d) {
    const AiView& v = d.v;
    const auto& types = d.catalog().units;
    const std::int32_t radius = d.profile.engage_radius_tiles;

    std::vector<const UnitSeen*> field;
    std::int64_t sx = 0;
    std::int64_t sy = 0;
    for (const UnitSeen& s : v.soldiers) {
        if ((s.target != entt::null || s.attack_move) && chebyshev(s.tile, v.base) > d.profile.defend_radius_tiles) {
            field.push_back(&s);
            sx += s.tile.x;
            sy += s.tile.y;
        }
    }
    std::optional<TileCoord> field_center;
    if (!field.empty()) {
        const auto n = static_cast<std::int64_t>(field.size());
        const TileCoord center{static_cast<std::int32_t>(sx / n), static_cast<std::int32_t>(sy / n)};
        field_center = center;
        std::int64_t own = 0;
        for (const UnitSeen* s : field) {
            own += chebyshev(s->tile, center) <= radius ? strength(types[s->type], s->hp) : 0;
        }
        std::int64_t enemy = 0;
        for (const UnitSeen& e : v.enemies) {
            enemy += e.armed && chebyshev(e.tile, center) <= radius ? strength(types[e.type], e.hp) : 0;
        }
        // Morale (D3): if the army wavers, it retreats before it routs.
        std::int64_t morale = 0;
        std::int64_t counted = 0;
        for (const UnitSeen* s : field) {
            if (const Morale* m = d.registry.try_get<Morale>(s->entity)) {
                morale += m->value;
                ++counted;
            }
        }
        const bool shaken = d.profile.retreat_morale > 0 && counted > 0 && enemy > 0 &&
                            morale < std::int64_t{d.profile.retreat_morale} * counted;
        if ((enemy > 0 && own * kPercent < enemy * d.profile.retreat_ratio_percent) || shaken) {
            Command c = d.order(CommandType::Move);
            c.target = v.base;
            for (const UnitSeen* s : field) {
                c.units.push_back(entt::to_integral(s->entity));
            }
            d.out.push_back(std::move(c));
            return;
        }
    }

    const auto target = attack_target(d);
    if (!target) {
        return;
    }
    // Stragglers: idle far from home and with no enemy in sight (for example, when the
    // target that concentrate assigned them falls, which ends their attack-move). They
    // join the army fighting on campaign or, if there is none, carry on towards the
    // target. Those with enemies in sight are left alone: they choose a target on their own, and
    // reordering them at every decision would cut their attack short (measured in the tourney).
    std::vector<entt::entity> stranded;
    std::vector<entt::entity> home;
    for (const entt::entity e : v.idle_army) {
        const TileCoord t = tile_of(d.registry.get<Position>(e));
        if (chebyshev(t, v.base) <= d.profile.defend_radius_tiles) {
            home.push_back(e);
            continue;
        }
        const std::int32_t sight = types[d.registry.get<Unit>(e).type].combat.sight_tiles;
        const auto in_sight = [&](TileCoord o) { return chebyshev(o, t) <= sight; };
        if (std::ranges::none_of(v.enemy_units, in_sight) && std::ranges::none_of(v.enemy_buildings, in_sight)) {
            stranded.push_back(e);
        }
    }
    if (!stranded.empty()) {
        Command c = d.order(CommandType::AttackMove);
        c.target = field_center ? *field_center : *target;
        c.units = ids(stranded);
        d.out.push_back(std::move(c));
    }

    if (v.threatened || std::cmp_less(home.size(), d.profile.min_attack_army)) {
        return;
    }
    std::int64_t own_total = 0;
    for (const UnitSeen& s : v.soldiers) {
        own_total += strength(types[s.type], s.hp);
    }
    const std::int64_t enemy_total = enemy_armed_strength(d);
    // At night the rival sees half as far: less advantage is enough to attack (D2).
    std::int32_t ratio = d.profile.attack_ratio_percent;
    if (d.profile.night_attack_ratio_percent > 0 && d.vision != nullptr && d.vision->enabled() &&
        d.vision->daylight_percent(d.tick) < kPercent) {
        ratio = d.profile.night_attack_ratio_percent;
    }
    if (own_total * kPercent < enemy_total * ratio) {
        return;
    }
    Command c = d.order(CommandType::AttackMove);
    c.target = *target;
    c.units = ids(home);
    d.out.push_back(std::move(c));
    ++d.ai.waves_sent;
}

// Concentrated fire: each fighting unit chooses, among the armed enemies in its
// sight, the one that needs the fewest of its blows to fall (on a tie, the nearest).
// Enemy villagers do not count: first what threatens the army.
void focus_fire(Decision& d) {
    const AiView& v = d.v;
    const auto& types = d.catalog().units;
    std::vector<std::pair<entt::entity, std::vector<std::uint32_t>>> orders;  // blanco, atacantes
    for (const UnitSeen& s : v.soldiers) {
        if (s.target == entt::null && !s.attack_move) {
            continue;
        }
        const UnitType& me = types[s.type];
        const std::int32_t sight = me.combat.sight_tiles;
        const UnitSeen* best = nullptr;
        std::int64_t best_hits = std::numeric_limits<std::int64_t>::max();
        std::int32_t best_dist = std::numeric_limits<std::int32_t>::max();
        for (const UnitSeen& e : v.enemies) {
            const std::int32_t dist = chebyshev(e.tile, s.tile);
            if (!e.armed || dist > sight) {
                continue;
            }
            const CombatStats& t = types[e.type].combat;
            const std::int64_t dmg = hit_damage(me.combat, kPercent, t.armor_melee, t.armor_pierce, t.armor_class);
            const std::int64_t hits = (e.hp + dmg - 1) / dmg;
            if (hits < best_hits || (hits == best_hits && dist < best_dist)) {
                best_hits = hits;
                best_dist = dist;
                best = &e;
            }
        }
        if (best == nullptr || best->entity == s.target) {
            continue;
        }
        auto it = std::ranges::find(orders, best->entity, &std::pair<entt::entity, std::vector<std::uint32_t>>::first);
        if (it == orders.end()) {
            orders.emplace_back(best->entity, std::vector<std::uint32_t>{});
            it = orders.end() - 1;
        }
        it->second.push_back(entt::to_integral(s.entity));
    }
    for (auto& [target, attackers] : orders) {
        Command c = d.order(CommandType::Attack);
        c.object = entt::to_integral(target);
        c.units = std::move(attackers);
        d.out.push_back(std::move(c));
    }
}

// Assault: if the army on campaign cannot reach its target (an enclosure with no
// gate of its own to go through), it breaches the nearest stretch of enemy wall: the
// engines strike it, the infantry able to do so climbs it if there is wood for ladders and
// the rest attack it (wood burns; stone only yields to siege). Gates are not
// needed: whoever reaches one stays in front of it and attacks it on their own.
void assault(Decision& d) {
    const AiView& v = d.v;
    const auto target = attack_target(d);
    if (!target) {
        return;
    }
    std::vector<const UnitSeen*> field;
    for (const UnitSeen& s : v.soldiers) {
        if (chebyshev(s.tile, v.base) > d.profile.defend_radius_tiles &&
            !d.registry.any_of<Climbing, Garrisoned>(s.entity)) {
            field.push_back(&s);
        }
    }
    if (field.empty()) {
        return;
    }
    // Does it share a component with some tile next to the target? Then it can get there.
    const std::uint32_t army_comp = d.grid.component(field.front()->tile);
    if (army_comp == 0) {
        return;
    }
    constexpr std::int32_t kReachRing = 3;  // the target can take up to 3x3 tiles
    for (std::int32_t dy = -kReachRing; dy <= kReachRing; ++dy) {
        for (std::int32_t dx = -kReachRing; dx <= kReachRing; ++dx) {
            if (d.grid.component({target->x + dx, target->y + dy}) == army_comp) {
                return;
            }
        }
    }
    // Enclosed: the stretch of enemy wall (or gate) nearest to the army.
    std::int64_t sx = 0;
    std::int64_t sy = 0;
    for (const UnitSeen* s : field) {
        sx += s->tile.x;
        sy += s->tile.y;
    }
    const auto n = static_cast<std::int64_t>(field.size());
    const TileCoord center{static_cast<std::int32_t>(sx / n), static_cast<std::int32_t>(sy / n)};
    const auto& buildings = d.catalog().buildings;
    std::optional<std::size_t> best;
    std::int32_t best_d = std::numeric_limits<std::int32_t>::max();
    for (std::size_t i = 0; i < v.enemy_building_entities.size(); ++i) {
        const BuildingType& bt = buildings[v.enemy_building_types[i]];
        if (!bt.climbable && !bt.gate) {
            continue;
        }
        const std::int32_t dist = chebyshev(v.enemy_buildings[i], center);
        if (dist < best_d) {
            best_d = dist;
            best = i;
        }
    }
    if (!best) {
        return;
    }
    const entt::entity wall = v.enemy_building_entities[*best];
    if (!d.registry.valid(wall)) {
        return;  // remembered, but no longer there
    }
    const BuildingType& wt = buildings[v.enemy_building_types[*best]];
    const bool wood = wt.material == Material::Wood;
    const auto& types = d.catalog().units;
    Command hit = d.order(CommandType::Attack);
    hit.object = entt::to_integral(wall);
    Command climb = d.order(CommandType::Climb);
    climb.object = hit.object;
    for (const UnitSeen* s : field) {
        if (s->target == wall) {
            continue;  // already on it
        }
        const UnitType& t = types[s->type];
        if (t.combat.siege || (wood && !t.combat.buildings_only)) {
            hit.units.push_back(entt::to_integral(s->entity));
        } else if (wt.climbable && t.climbs && affordable(d.budget, d.params.ladder_cost)) {
            for (std::size_t r = 0; r < kResourceCount; ++r) {
                d.budget[r] -= d.params.ladder_cost[r];
            }
            climb.units.push_back(entt::to_integral(s->entity));
        }
    }
    for (Command* c : {&hit, &climb}) {
        if (!c->units.empty()) {
            d.out.push_back(std::move(*c));
        }
    }
}

// Medical (D1): a medical post next to the base when there is an army; villagers as
// nurses until its places are full; surgeons; and the wounded who are not fighting, to the post.
void medicine(Decision& d) {
    AiView& v = d.v;
    if (!d.params.medical_post || v.own_type_count.empty()) {
        return;
    }
    const BuildingTypeId post_type = *d.params.medical_post;
    if (v.own_type_count[post_type] == 0) {
        if (!v.threatened && std::cmp_greater_equal(v.army.size(), d.profile.medical_min_army) && v.barracks_complete) {
            d.place(post_type, v.base);
        }
        return;
    }
    // The nearest own post in use to the base.
    entt::entity post = entt::null;
    std::int32_t best = std::numeric_limits<std::int32_t>::max();
    for (const auto [e, b, f, o] : d.registry.view<const Building, const Footprint, const Owner>().each()) {
        if (o.player == d.me() && b.type == post_type && b.working()) {
            const std::int32_t dist = chebyshev(center_of(f), v.base);
            if (dist < best) {
                best = dist;
                post = e;
            }
        }
    }
    if (post == entt::null) {
        return;
    }
    const BuildingType& pt = d.catalog().buildings[post_type];
    // Staff: surgeons and villagers tending it.
    std::int32_t staff = 0;
    std::int32_t surgeons = 0;
    for (const auto [e, u, o] : d.registry.view<const Unit, const Owner>().each()) {
        if (o.player != d.me()) {
            continue;
        }
        if (d.params.surgeon && u.type == *d.params.surgeon) {
            ++surgeons;
        }
        const Worker* w = d.registry.try_get<Worker>(e);
        const Carer* c = d.registry.try_get<Carer>(e);
        if ((w != nullptr && w->task == WorkerTask::Nurse && w->building == post) || (c != nullptr && c->post == post)) {
            ++staff;
        }
    }
    if (d.params.surgeon && surgeons < d.profile.surgeons) {
        const ProductionQueue* q = d.registry.try_get<ProductionQueue>(post);
        const Stock& cost = d.catalog().units[*d.params.surgeon].cost;
        if (q != nullptr && q->items.empty() && affordable(d.budget, cost)) {
            Command c = d.order(CommandType::Train);
            c.object = entt::to_integral(post);
            c.kind = *d.params.surgeon;
            d.out.push_back(std::move(c));
            spend(d.budget, cost);
        }
    }
    if (staff < pt.nurses) {
        const auto nurses = d.take_builders(1);
        if (!nurses.empty()) {
            Command c = d.order(CommandType::Tend);
            c.object = entt::to_integral(post);
            c.units = ids(nurses);
            d.out.push_back(std::move(c));
        }
    }
    // Wounded who are not fighting: to the post.
    Command treat = d.order(CommandType::Treat);
    treat.object = entt::to_integral(post);
    for (const UnitSeen& s : v.soldiers) {
        if (s.target != entt::null || !d.catalog().units[s.type].treatable ||
            d.registry.any_of<Patient, Reorganizing, Routing, Garrisoned, Climbing>(s.entity)) {
            continue;
        }
        const std::int32_t max_hp = d.registry.get<Health>(s.entity).max_hp;
        if (std::int64_t{s.hp} * kPercent < std::int64_t{max_hp} * d.profile.wounded_percent) {
            treat.units.push_back(entt::to_integral(s.entity));
        }
    }
    if (!treat.units.empty()) {
        d.out.push_back(std::move(treat));
    }
}

// Point `dist` tiles from `from` towards `to` (`from` if they coincide).
TileCoord step_toward(TileCoord from, TileCoord to, std::int32_t dist) {
    const std::int32_t dx = to.x - from.x;
    const std::int32_t dy = to.y - from.y;
    const std::int32_t len = std::max(std::abs(dx), std::abs(dy));
    if (len == 0) {
        return from;
    }
    const std::int32_t k = std::min(dist, len);
    return {from.x + dx * k / len, from.y + dy * k / len};
}

// Ambush (D2): with fog, some ranged units wait still in a forest clearing
// on the enemy's way; among the trees they are not seen until the enemy is on top of them.
void ambush(Decision& d) {
    AiView& v = d.v;
    auto& team = d.ai.ambushers;
    std::erase_if(team, [&](entt::entity e) {
        return !d.registry.valid(e) || !d.registry.all_of<Owner>(e) || d.registry.get<Owner>(e).player != d.me();
    });
    for (const entt::entity e : team) {
        std::erase(v.idle_army, e);  // the ambushers are not troops for the other modules
    }
    const auto target = attack_target(d);
    if (d.vision == nullptr || !d.vision->enabled() || !target || d.profile.ambush_size <= 0 || v.threatened) {
        return;
    }
    if (d.ai.ambush_spot.x < 0) {
        // The clearing with the most trees around it near the chosen point.
        const TileCoord aim = step_toward(v.base, *target, d.profile.ambush_distance_tiles);
        // The base is under a building: its region is that of some free tile beside it.
        std::uint32_t home_comp = 0;
        for (std::int32_t r = 1; r <= d.profile.defend_radius_tiles && home_comp == 0; ++r) {
            for (std::int32_t dx = -r; dx <= r && home_comp == 0; ++dx) {
                home_comp = d.grid.component({v.base.x + dx, v.base.y + r});
            }
        }
        const std::int32_t search = d.profile.ambush_search_tiles;
        const std::int32_t wood = d.profile.ambush_wood_tiles;
        std::int32_t best_trees = d.profile.ambush_min_trees - 1;
        std::int32_t best_d = std::numeric_limits<std::int32_t>::max();
        for (std::int32_t y = aim.y - search; y <= aim.y + search; ++y) {
            for (std::int32_t x = aim.x - search; x <= aim.x + search; ++x) {
                const TileCoord t{x, y};
                if (!d.grid.passable(t) || d.grid.component(t) != home_comp) {
                    continue;
                }
                std::int32_t trees = 0;
                for (std::int32_t wy = y - wood; wy <= y + wood; ++wy) {
                    for (std::int32_t wx = x - wood; wx <= x + wood; ++wx) {
                        const entt::entity o = d.economy.occupant({wx, wy});
                        const ResourceNode* n = o != entt::null ? d.registry.try_get<ResourceNode>(o) : nullptr;
                        trees += n != nullptr && n->kind == Resource::Wood && !d.registry.all_of<Owner>(o) ? 1 : 0;
                    }
                }
                const std::int32_t dist = chebyshev(t, aim);
                if (trees > best_trees || (trees == best_trees && trees >= d.profile.ambush_min_trees && dist < best_d)) {
                    best_trees = trees;
                    best_d = dist;
                    d.ai.ambush_spot = t;
                }
            }
        }
        if (d.ai.ambush_spot.x < 0) {
            d.ai.ambush_spot = {-2, -2};  // there is no usable forest: it does not search again
        }
    }
    if (d.ai.ambush_spot.x < 0) {
        return;
    }
    // Complete the group with idle ranged units at home.
    std::vector<entt::entity> fresh;
    for (auto it = v.idle_army.begin(); it != v.idle_army.end() && std::cmp_less(team.size(), d.profile.ambush_size);) {
        const UnitType& t = d.catalog().units[d.registry.get<Unit>(*it).type];
        if (t.combat.projectile_speed.raw() != 0 && chebyshev(tile_of(d.registry.get<Position>(*it)), v.base) <=
                                                         d.profile.defend_radius_tiles) {
            team.push_back(*it);
            fresh.push_back(*it);
            it = v.idle_army.erase(it);
        } else {
            ++it;
        }
    }
    if (fresh.empty()) {
        return;
    }
    Command go = d.order(CommandType::Move);
    go.target = d.ai.ambush_spot;
    go.units = ids(fresh);
    d.out.push_back(std::move(go));
    Command hold = d.order(CommandType::SetStance);
    hold.kind = static_cast<std::uint8_t>(Stance::HoldGround);
    hold.units = ids(fresh);
    d.out.push_back(std::move(hold));
}

// Towers (D2): it raises towers tower_offset_tiles from the base, towards the enemy; if
// the base is attacked, the idle ranged units garrison them.
void towers(Decision& d) {
    AiView& v = d.v;
    if (!d.params.tower || d.profile.towers <= 0 || v.own_type_count.empty()) {
        return;
    }
    const BuildingTypeId tower = *d.params.tower;
    if (!v.threatened) {
        if (v.own_type_count[tower] < d.profile.towers && v.barracks_complete) {
            const auto target = attack_target(d);
            const TileCoord mirror{d.grid.width() - 1 - v.base.x, d.grid.height() - 1 - v.base.y};
            d.place(tower, step_toward(v.base, target.value_or(mirror), d.profile.tower_offset_tiles));
        }
        return;
    }
    const std::int32_t places = d.catalog().buildings[tower].garrison;
    for (const auto [e, b, o] : d.registry.view<const Building, const Owner>().each()) {
        if (o.player != d.me() || b.type != tower || !b.working()) {
            continue;
        }
        std::int32_t inside = 0;
        for (const auto [g, gar] : d.registry.view<const Garrisoned>().each()) {
            inside += gar.tower == e ? 1 : 0;
        }
        Command c = d.order(CommandType::Garrison);
        c.object = entt::to_integral(e);
        for (auto it = v.idle_army.begin(); it != v.idle_army.end() && inside < places;) {
            const UnitType& t = d.catalog().units[d.registry.get<Unit>(*it).type];
            if (t.combat.projectile_speed.raw() != 0 && !d.registry.all_of<Garrisoned>(*it)) {
                c.units.push_back(entt::to_integral(*it));
                ++inside;
                it = v.idle_army.erase(it);
            } else {
                ++it;
            }
        }
        if (!c.units.empty()) {
            d.out.push_back(std::move(c));
        }
    }
}

// Tactics (D3): formations depending on the situation and forced march to come back and defend.
//   - On campaign with no enemies near: column (marches faster).
//   - With armed enemies within formation_engage_tiles: ranged units, in line; the
//     infantry, in square if there is enemy cavalry near; otherwise, no formation.
//   - If the base is attacked, whoever is far away comes back at forced march; at home, normal pace.
void tactics(Decision& d) {
    const AiView& v = d.v;
    const auto& units = d.catalog().units;
    std::array<std::vector<std::uint32_t>, 4> forms;  // by FormationKind
    std::vector<std::uint32_t> forced;
    std::vector<std::uint32_t> normal;
    for (const UnitSeen& s : v.soldiers) {
        const UnitType& t = units[s.type];
        const bool home = chebyshev(s.tile, v.base) <= d.profile.defend_radius_tiles;
        if (const Fatigue* f = d.registry.try_get<Fatigue>(s.entity)) {
            const bool want = d.profile.defend_forced_march && v.threatened && !home;
            if (want != f->forced) {
                (want ? forced : normal).push_back(entt::to_integral(s.entity));
            }
        }
        if (d.profile.formation_engage_tiles <= 0 || t.combat.buildings_only) {
            continue;
        }
        FormationKind want = FormationKind::None;
        if (!home) {
            bool enemy_near = false;
            bool cavalry_near = false;
            for (const UnitSeen& e : v.enemies) {
                if (e.armed && chebyshev(e.tile, s.tile) <= d.profile.formation_engage_tiles) {
                    enemy_near = true;
                    cavalry_near = cavalry_near || units[e.type].combat.armor_class == d.params.cavalry_class;
                }
            }
            const bool ranged = t.combat.projectile_speed.raw() != 0;
            if (!enemy_near) {
                want = FormationKind::Column;
            } else if (ranged) {
                want = FormationKind::Line;
            } else if (cavalry_near && t.combat.armor_class != d.params.cavalry_class) {
                want = FormationKind::Square;
            }
        }
        const Formation* f = d.registry.try_get<Formation>(s.entity);
        const FormationKind now = f != nullptr ? f->kind : FormationKind::None;
        if (now != want) {
            forms[static_cast<std::size_t>(want)].push_back(entt::to_integral(s.entity));
        }
    }
    for (std::size_t k = 0; k < forms.size(); ++k) {
        if (!forms[k].empty()) {
            Command c = d.order(CommandType::SetStance);
            c.kind = static_cast<std::uint8_t>(kFormationBase + k);
            c.units = std::move(forms[k]);
            d.out.push_back(std::move(c));
        }
    }
    const std::array<std::pair<std::vector<std::uint32_t>*, std::uint8_t>, 2> paces{
        {{&forced, kPaceForced}, {&normal, kPaceNormal}}};
    for (const auto& [list, kind] : paces) {
        if (!list->empty()) {
            Command c = d.order(CommandType::SetStance);
            c.kind = kind;
            c.units = std::move(*list);
            d.out.push_back(std::move(c));
        }
    }
}

// Blacksmith (D3): with forge_at_villagers villagers, it builds one; once finished, it researches the
// first affordable upgrade for the classes in its army (or those it trains).
void forge(Decision& d) {
    const AiView& v = d.v;
    if (!d.params.forge || v.own_type_count.empty() || v.threatened) {
        return;
    }
    const BuildingTypeId type = *d.params.forge;
    if (v.own_type_count[type] == 0) {
        if (std::cmp_greater_equal(v.workers.size(), d.profile.forge_at_villagers) && v.barracks_complete) {
            d.place(type, v.base);
        }
        return;
    }
    std::uint32_t classes = 0;
    for (const UnitTypeId u : d.profile.army) {
        classes |= 1U << d.catalog().units[u].combat.armor_class;
    }
    for (const auto [e, b, o] : d.registry.view<const Building, const Owner>().each()) {
        if (o.player != d.me() || b.type != type) {
            continue;
        }
        const auto& ups = d.catalog().upgrades;
        for (std::size_t u = 0; u < ups.size(); ++u) {
            const auto id = static_cast<UpgradeId>(u);
            if ((ups[u].classes & classes) == 0 || !d.economy.can_research(d.registry, d.me(), e, id) ||
                !affordable(d.budget, ups[u].cost)) {
                continue;
            }
            Command c = d.order(CommandType::Research);
            c.object = entt::to_integral(e);
            c.kind = id;
            d.out.push_back(std::move(c));
            spend(d.budget, ups[u].cost);
            return;
        }
    }
}

// Market (C3): with villagers to spare, a market; in it, one trade per decision
// (prices move with each one). It sells a lot of whatever is above its threshold and, with
// the gold it does not keep, buys what it has least of in proportion to its gathering
// split. Idle gold and stone make no villagers or troops; traded, they do.
void market(Decision& d) {
    constexpr std::size_t kGold = resource_index(Resource::Gold);
    const AiView& v = d.v;
    if (!d.params.market || d.market == nullptr || !d.market->enabled() || v.own_type_count.empty() ||
        v.threatened || d.profile.market_at_villagers <= 0) {
        return;
    }
    const BuildingTypeId type = *d.params.market;
    if (v.own_type_count[type] == 0) {
        if (std::cmp_greater_equal(v.workers.size(), d.profile.market_at_villagers) && v.barracks_complete) {
            const Stock& cost = d.catalog().buildings[type].cost;
            if (affordable(d.budget, cost)) {
                d.place(type, v.base);
            } else {
                // It saves for it: what it costs is not spent on anything else until it has it.
                for (std::size_t r = 0; r < kResourceCount; ++r) {
                    d.budget[r] = std::max(d.budget[r] - cost[r], 0);
                }
            }
        }
        return;
    }
    entt::entity at = entt::null;
    for (const auto [e, b, o] : d.registry.view<const Building, const Owner>().each()) {
        if (o.player == d.me() && b.type == type && b.working()) {
            at = e;
            break;
        }
    }
    if (at == entt::null) {
        return;  // still under construction
    }
    const MarketParams& mp = d.market->params();
    const auto trade = [&](std::size_t r, bool sell) {
        Command c = d.order(CommandType::Trade);
        c.object = entt::to_integral(at);
        c.kind = static_cast<std::uint8_t>(r | (sell ? kSellBit : 0U));
        d.out.push_back(std::move(c));
    };
    if (d.profile.market_sell_above > 0) {
        for (std::size_t r = 0; r < kResourceCount; ++r) {
            if (r != kGold && mp.base_price[r] > 0 && d.budget[r] >= d.profile.market_sell_above + mp.lot) {
                trade(r, true);
                d.budget[r] -= mp.lot;
                d.budget[kGold] += d.market->sell_price(r);
                return;
            }
        }
    }
    // What it has least of for what it wants to gather of it (without a split, it does not buy it).
    std::optional<std::size_t> want;
    std::int64_t want_score = std::numeric_limits<std::int64_t>::max();
    for (std::size_t r = 0; r < kResourceCount; ++r) {
        const std::int32_t share = d.profile.gather_percent[r];
        if (r == kGold || mp.base_price[r] <= 0 || share <= 0) {
            continue;
        }
        const std::int64_t score = std::int64_t{d.budget[r]} * kPercent / share;
        if (score < want_score) {
            want_score = score;
            want = r;
        }
    }
    if (!want) {
        return;
    }
    const std::int32_t price = d.market->prices()[*want];
    if (price <= d.profile.market_max_price && d.budget[kGold] >= d.profile.market_keep_gold + price) {
        trade(*want, false);
        d.budget[kGold] -= price;
    }
}

using BehaviorFn = void (*)(Decision&);
constexpr std::array<BehaviorFn, static_cast<std::size_t>(AiBehavior::Count)> kBehaviors{
    defend, villagers, houses, barracks, farms, dropoffs, builders, gather, army, attack,
    army_counter, attack_strength, focus_fire, workshop, extinguish, raid, resupply, logistics, explore,
    assault, medicine, ambush, towers, tactics, forge, market,
};

}  // namespace

AiSystem::AiSystem(const AiParams& params, const SupplyParams& supply, const std::vector<AiSeat>& seats)
    : params_(params), supply_(supply) {
    for (const AiSeat& seat : seats) {
        AiPlayerState s;
        s.player = seat.player;
        s.wave_size = params_.profiles[seat.profile].first_wave;
        players_.push_back(s);
        profiles_.push_back(seat.profile);
    }
}

void AiSystem::add_seat(AiSeat seat, std::size_t player_count) {
    if (seat.player >= player_count || seat.profile >= params_.profiles.size() ||
        std::ranges::any_of(players_, [&](const AiPlayerState& p) { return p.player == seat.player; })) {
        return;
    }
    AiPlayerState s;
    s.player = seat.player;
    s.wave_size = params_.profiles[seat.profile].first_wave;
    players_.push_back(s);
    profiles_.push_back(seat.profile);
}

void AiSystem::think(const entt::registry& registry, const EconomySystem& economy, const PassGrid& grid, Tick tick,
                     std::vector<Command>& out, const VisionSystem* vision, const MarketSystem* market) {
    const auto interval = static_cast<std::uint32_t>(std::max(params_.think_interval_ticks, 1));
    for (std::size_t i = 0; i < players_.size(); ++i) {
        AiPlayerState& ai = players_[i];
        // Spread out: player p decides on the ticks with tick % interval == p % interval.
        if ((tick + interval - static_cast<std::uint32_t>(ai.player) % interval) % interval != 0) {
            continue;
        }
        const AiProfile& profile = params_.profiles[profiles_[i]];
        if ((tick / interval) % static_cast<std::uint32_t>(std::max(profile.think_every, 1)) != 0) {
            continue;  // slower reflexes: it does not decide this time
        }
        const PlayerState& ps = economy.players()[ai.player];
        Decision d{registry, economy,  grid, params_, supply_, params_.profiles[profiles_[i]], ai, tick, out, ps, {},
                   ps.stock, ps.population};
        d.vision = vision;
        d.market = market;
        if (!perceive(d)) {
            continue;  // derrotado
        }
        if (vision != nullptr && vision->enabled()) {
            // Memory of the enemy army: what is seen now or, if more, what was seen
            // and is being forgotten.
            const std::size_t n = economy.catalog().units.size();
            std::vector<std::int64_t> seen(n, 0);
            for (const UnitSeen& e : d.v.enemies) {
                seen[e.type] += kMilliUnit;
            }
            ai.enemy_seen_milli.resize(n, 0);
            for (std::size_t t = 0; t < n; ++t) {
                std::int64_t& m = ai.enemy_seen_milli[t];
                m = std::max(seen[t], m - m * params_.enemy_memory_decay_permille / kMilliUnit);
            }
            d.v.use_estimate = true;
            d.v.enemy_estimate_milli = ai.enemy_seen_milli;
        }
        // Reserve for the rations of those who eat: outside the budget.
        std::int64_t eaters = 0;
        for (const auto [e, s, o] : registry.view<const Supply, const Owner>().each()) {
            eaters += o.player == ai.player && economy.catalog().units[registry.get<Unit>(e).type].supply.rations > 0;
        }
        for (std::size_t r = 0; r < kResourceCount; ++r) {
            const std::int64_t reserve = eaters * supply_.ration_cost[r] * d.profile.upkeep_reserve_percent / kPercent;
            d.budget[r] = static_cast<std::int32_t>(std::max<std::int64_t>(d.budget[r] - reserve, 0));
        }
        for (const AiBehavior b : d.profile.behaviors) {
            kBehaviors[static_cast<std::size_t>(b)](d);
        }
    }
}

void AiSystem::hash_into(StateHasher& h) const {
    h.add_u64(players_.size());
    for (const AiPlayerState& ai : players_) {
        h.add_u32(ai.player);
        h.add_i32(ai.wave_size);
        h.add_i32(ai.army_cycle);
        h.add_i32(ai.waves_sent);
        // What only exists with fog of war is included only if it exists: without fog, the
        // hash is the usual one.
        if (!ai.ambushers.empty() || ai.ambush_spot.x != -1) {
            h.add_u64(ai.ambushers.size());
            for (const entt::entity e : ai.ambushers) {
                h.add_u32(entt::to_integral(e));
            }
            h.add_i32(ai.ambush_spot.x);
            h.add_i32(ai.ambush_spot.y);
        }
        if (!ai.scouts.empty() || !ai.explore_done.empty() || !ai.enemy_seen_milli.empty()) {
            h.add_u64(ai.scouts.size());
            for (std::size_t i = 0; i < ai.scouts.size(); ++i) {
                h.add_u32(entt::to_integral(ai.scouts[i]));
                h.add_i32(ai.scout_targets[i].x);
                h.add_i32(ai.scout_targets[i].y);
            }
            h.add_u64(ai.explore_done.size());
            for (const TileCoord t : ai.explore_done) {
                h.add_i32(t.x);
                h.add_i32(t.y);
            }
            h.add_u64(ai.enemy_seen_milli.size());
            for (const std::int64_t m : ai.enemy_seen_milli) {
                h.add_u64(static_cast<std::uint64_t>(m));
            }
        }
    }
}

}  // namespace realms::sim
