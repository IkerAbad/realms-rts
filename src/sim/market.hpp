#pragma once

// Market and trade (C3). In an own market, lots of a resource are bought or sold
// for gold. Prices are the same for everyone: buying makes things dearer and selling cheaper, and
// over time they return to their base price. Selling leaves a commission to the merchant.
//
// Caravans: baggage (pack mule, cart) with the TradeRoute order goes back and forth between the
// nearest own market and the own market it is given, and on each arrival it gives
// gold in proportion to the distance between both: the long-distance trade of the
// Champagne fairs, which "linked the cloth-producing cities of the Low Countries with
// the Italian dyeing and exporting centers" (Wikipedia, "Champagne fairs").
//
// Determinism: integer prices; caravans iterated in entity order.

#include <array>
#include <cstdint>
#include <span>
#include <vector>

#include <entt/entity/registry.hpp>

#include "sim/economy.hpp"
#include "sim/movement.hpp"
#include "sim/tick.hpp"
#include "sim/units.hpp"

namespace realms::sim {

class StateHasher;

// Trade: kind = resource index, plus kSellBit to sell.
inline constexpr std::uint8_t kSellBit = 0x80;

// Caravan between two own markets.
struct Caravan {
    entt::entity from = entt::null;
    entt::entity to = entt::null;
    bool outbound = true;          // towards to (otherwise, back to from)
    std::uint32_t move_order = 0;
    std::int32_t approaches = 0;   // arrivals without reaching the market (on the second, it gives up)
};

// data/config/engine.toml, section [market].
struct MarketParams {
    bool enabled = false;
    std::int32_t lot = 1;                                // unidades por compra o venta
    std::array<std::int32_t, kResourceCount> base_price{};  // gold per lot (0: no trade)
    std::int32_t price_step = 0;                         // how much each trade raises or lowers it
    std::int32_t min_price = 1;
    std::int32_t max_price = 1;
    std::int32_t sell_fee_percent = 0;
    std::int32_t recover_interval_ticks = 1;             // every so many ticks, 1 towards the base
    std::int32_t caravan_gold_milli_per_tile = 0;        // thousandths of gold per route tile
    Fixed caravan_reach;
};

class MarketSystem {
public:
    MarketSystem(const MarketParams& params, std::vector<UnitType> units, std::vector<BuildingType> buildings);

    void apply(entt::registry& registry, MovementSystem& movement, EconomySystem& economy, const Command& command,
               std::span<const entt::entity> units, std::uint32_t& next_order_id, Tick tick);
    void update(entt::registry& registry, MovementSystem& movement, EconomySystem& economy,
                std::uint32_t& next_order_id, Tick tick);

    [[nodiscard]] bool enabled() const noexcept { return params_.enabled; }
    [[nodiscard]] const MarketParams& params() const noexcept { return params_; }
    [[nodiscard]] const std::array<std::int32_t, kResourceCount>& prices() const noexcept { return price_; }
    // Gold that selling a lot of r gives now (after the commission).
    [[nodiscard]] std::int32_t sell_price(std::size_t r) const noexcept;
    [[nodiscard]] bool is_market(const entt::registry& registry, entt::entity b, PlayerId player) const;
    // Gold earned by p's caravans (statistic; not part of the state).
    [[nodiscard]] std::int32_t caravan_gold(PlayerId p) const noexcept {
        return p < caravan_gold_.size() ? caravan_gold_[p] : 0;
    }
    void hash_into(StateHasher& h, const entt::registry& registry) const;

private:
    [[nodiscard]] entt::entity nearest_market(const entt::registry& registry, PlayerId player, FVec2 pos,
                                              entt::entity exclude) const;
    void head_to(entt::registry& registry, MovementSystem& movement, entt::entity e, Caravan& c,
                 std::uint32_t& next_order_id, Tick tick) const;

    MarketParams params_;
    std::vector<UnitType> units_;
    std::vector<BuildingType> buildings_;
    std::array<std::int32_t, kResourceCount> price_{};
    std::vector<std::int32_t> caravan_gold_;
    std::vector<std::int32_t> gold_milli_;  // per player: thousandths of gold not added yet
    bool used_ = false;  // someone has traded: from then on, prices are part of the hash
};

}  // namespace realms::sim
