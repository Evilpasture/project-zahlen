// Copyright (C) 2026 Evilpasture | housemaster@evilpasture.org
// SPDX-License-Identifier: GPL-3.0-or-later

#include <Zahlen/Math/Vec3.hpp>
#include "Simulator.hpp"
#include "Components.hpp"
#include <Zahlen/COM/ITaskSystem.hpp>
#include <Zahlen/COM/IEntities.hpp>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <utility>

namespace ZHLN::ALife {

// --- Package-Safe Math Helper ---
static auto MoveTowards(DVec3 current, DVec3 target, float max_dist) -> DVec3 {
    DVec3 diff = target - current; // Keep as DVec3 to handle single/double precision correctly
    double     d2   = diff.LengthSquared();

    if (d2 < static_cast<double>(max_dist * max_dist) || d2 < 0.0001) {
        return target;
    }

    double d = std::sqrt(d2);
    return current + diff / d * static_cast<double>(max_dist);
}

// --- Simulator Initialization ---

Simulator::Simulator(): Simulator(SimConfig {}, COM::Ref<ITaskSystem> {}) {
}

Simulator::Simulator(const SimConfig& config, COM::Ref<ITaskSystem> tasks):
    _grid(config.grid_width, config.grid_height, config.cell_size), _levelGraph(0), // Normally populated after creation
    _factionRegistry(config.max_factions), _tuning(config.default_tuning), _tasks(std::move(tasks)) {
}

void Simulator::SetRelation(uint32_t a, uint32_t b, float value) {
    _factionRegistry.SetRelation(a, b, value);
}

void Simulator::BroadcastEvent(const Event& event) {
    if (on_event) {
        on_event(*this, event);
    }
}

// --- Main Simulation Loop ---

void Simulator::Update(IEntities& world, float dt, DVec3 observer_pos) {

    // 1. Advance Game Time
    _gameTimeMS += static_cast<uint64_t>(dt * 1000.0f * _tuning.time_factor);

    const float game_dt           = dt * _tuning.time_factor;
    const float dist_sq_threshold = _tuning.switch_distance * _tuning.switch_distance;

    const auto entities = world.EntitiesWith<ALifeComponent>();
    if (entities.empty()) {
        return;
    }

    // --- PHASE 1: MOVEMENT & STATE SWITCHING (Parallel) ---
    ZHLN::ParallelFor(_tasks.Get(), static_cast<uint32_t>(entities.size()), 256, [&](uint32_t start, uint32_t end, uint32_t) -> void {
        for (uint32_t i = start; i < end; ++i) {
            Entity          e    = entities[i];
            auto* compPtr = world.Get<ALifeComponent>(e);
            if (compPtr == nullptr) continue;
            ALifeComponent& comp = *compPtr;

            if (comp.state == State::Dead) {
                continue;
            }

            // Handle Waiting
            if (comp.wait_time > 0) {
                comp.wait_time -= static_cast<int32_t>(game_dt);
                continue;
            }

            // Trigger "Think" callback if idle
            if (comp.target_node == INVALID_GRAPH_NODE && comp.path_count == 0 && on_think) {
                on_think(*this, e);
            }

            // Movement along path (A*)
            if (comp.path_index < comp.path_count && _levelGraph.GetNodeCount() > 0) {
                uint32_t   target_node = comp.path[comp.path_index];
                DVec3 target_pos  = _levelGraph.GetNode(target_node).position;

                float speed = comp.travel_speed;
                if (comp.is_fleeing) {
                    speed *= 1.5f;
                }

                comp.position = MoveTowards(comp.position, target_pos, speed * game_dt);

                if (comp.position.IsClose(target_pos, 0.01)) {
                    comp.current_node = target_node;
                    comp.path_index++;

                    if (comp.path_index >= comp.path_count) {
                        comp.path_count = 0;
                        if (on_task_completed) {
                            on_task_completed(*this, e);
                        }
                    }
                }
            }
            // Fallback: Direct Node Movement
            else if (comp.target_node != INVALID_GRAPH_NODE && _levelGraph.GetNodeCount() > 0) {
                DVec3 target_pos = _levelGraph.GetNode(comp.target_node).position;

                float speed = comp.travel_speed;
                if (comp.is_fleeing) {
                    speed *= 1.5f;
                }

                comp.position = MoveTowards(comp.position, target_pos, speed * game_dt);

                if (comp.position.IsClose(target_pos, 0.01)) {
                    comp.current_node = comp.target_node;
                    comp.target_node  = INVALID_GRAPH_NODE;
                    if (on_task_completed) {
                        on_task_completed(*this, e);
                    }
                }
            }

            // Distance-based Online/Offline State Switching
            float d2        = (comp.position - observer_pos).LengthSquared();
            State old_state = comp.state;

            if (comp.state == State::Offline && d2 < dist_sq_threshold) {
                comp.state = State::Online;
            } else if (comp.state == State::Online && d2 > dist_sq_threshold) {
                comp.state = State::Offline;
            }

            if (comp.state != old_state) {
                // Thread-safe if event callback uses ZHLN_LOCK or concurrent queues
                BroadcastEvent({EventType::StateChange, e, {.state_change = {.old_state = old_state, .new_state = comp.state}}});
            }
        }
    });

    // --- PHASE 2: SPATIAL GRID REBUILD (Serial) ---
    // Fast O(N) re-indexing of all entities into the spatial grid
    _grid.Clear();
    for (auto entitie: entities) {
        _grid.UpdateEntity(world, entitie, DVec3{-1, -1, -1}); // -1 forces fresh insertion
    }

    // --- PHASE 3: OFFLINE INTERACTIONS (Parallel) ---
    if (on_interaction) {
        ZHLN::ParallelFor(_tasks.Get(), static_cast<uint32_t>(entities.size()), 256, [&](uint32_t start, uint32_t end, uint32_t) -> void {
            std::vector<Entity> neighbors;
            neighbors.reserve(8);

            for (uint32_t i = start; i < end; ++i) {
                Entity          e    = entities[i];
                auto* compPtr = world.Get<ALifeComponent>(e);
            if (compPtr == nullptr) continue;
            ALifeComponent& comp = *compPtr;

                if (comp.state != State::Offline || comp.state == State::Dead) {
                    continue;
                }

                neighbors = _grid.Query(world, comp.position, 50.0f, std::move(neighbors));

                for (Entity neighbor: neighbors) {
                    if (neighbor != e) {
                        on_interaction(*this, e, neighbor);
                        break; // Only interact with one entity per tick
                    }
                }
            }
        });
    }

    _currentTickIdx++;
}

// --- Interaction Math ---

void Simulator::ResolveOfflineInteraction(IEntities& world, Entity e1, Entity e2) {
    auto* c1 = world.Get<ALifeComponent>(e1);
    auto* c2 = world.Get<ALifeComponent>(e2);
    if (!c1 || !c2) {
        return;
    }

    if (c1->state != State::Dead && c2->state != State::Dead) {
        float rel = _factionRegistry.GetRelation(c1->faction_id, c2->faction_id);

        if (rel < -0.5f) {
            // Combat Roll
            if ((std::rand() % 100) > _tuning.combat_hit_chance) {
                return;
            }

            int32_t dmg1 = (c1->power / 4) + (std::rand() % 5);
            int32_t dmg2 = (c2->power / 4) + (std::rand() % 5);

            c1->health -= dmg2;
            c2->health -= dmg1;

            if (c1->health < _tuning.combat_flee_threshold && c1->health > 0) {
                c1->is_fleeing = true;
            }
            if (c2->health < _tuning.combat_flee_threshold && c2->health > 0) {
                c2->is_fleeing = true;
            }

            c1->wait_time = _tuning.combat_wait_time;
            c2->wait_time = _tuning.combat_wait_time;

            if (c1->health <= 0) {
                c1->state      = State::Dead;
                c1->health     = 0;
                c1->loot_value = std::rand() % 50 + 10;
                BroadcastEvent({EventType::Death, e1, {.death = {e2}}});
            }

            if (c2->health <= 0) {
                c2->state      = State::Dead;
                c2->health     = 0;
                c2->loot_value = std::rand() % 50 + 10;
                BroadcastEvent({EventType::Death, e2, {.death = {e1}}});
            }
        }
    }
    // Scavenging: E1 loots E2
    else if (c1->state != State::Dead && c2->state == State::Dead && !c2->is_looted) {
        c1->power += (c2->loot_value / 10);
        c2->is_looted = true;
        _grid.RemoveEntity(world, e2);
    }
    // Scavenging: E2 loots E1
    else if (c2->state != State::Dead && c1->state == State::Dead && !c1->is_looted) {
        c2->power += (c1->loot_value / 10);
        c1->is_looted = true;
        _grid.RemoveEntity(world, e1);
    }
}

// --- Serialization ---

struct SaveHeader {
    uint32_t magic   = 0x414C4946; // "ALIF"
    uint32_t version = 1;
    uint32_t entity_count {};
};

struct SaveRecord {
    Entity         entity {};
    ALifeComponent comp;
};

auto Simulator::Save(const IEntities& entities, const char* filename) const -> bool {
    std::ofstream file(filename, std::ios::binary);
    if (!file.is_open()) return false;
    const auto list = entities.EntitiesWith<ALifeComponent>();
    std::vector<SaveRecord> records;
    records.reserve(list.size());
    for (const Entity e : list) {
        if (const auto* c = entities.Get<ALifeComponent>(e)) {
            records.push_back(SaveRecord {.entity = e, .comp = *c});
        }
    }
    const SaveHeader header {.entity_count = static_cast<uint32_t>(records.size())};
    file.write(reinterpret_cast<const char*>(&header), sizeof(header));
    if (!records.empty()) {
        file.write(reinterpret_cast<const char*>(records.data()), static_cast<std::streamsize>(records.size() * sizeof(SaveRecord)));
    }
    return static_cast<bool>(file);
}

auto Simulator::Load(IEntities& entities, const char* filename) -> bool {
    std::ifstream file(filename, std::ios::binary);
    if (!file.is_open()) return false;
    SaveHeader header {};
    file.read(reinterpret_cast<char*>(&header), sizeof(header));
    if (!file || header.magic != 0x414C4946u || header.version != 1u) return false;
    _grid.Clear();
    for (uint32_t i = 0; i < header.entity_count; ++i) {
        SaveRecord rec {};
        file.read(reinterpret_cast<char*>(&rec), sizeof(rec));
        if (!file) return false;
        const Entity fresh = entities.CreateEntity();
        rec.comp.self_entity  = fresh;
        rec.comp.next_in_grid = Entity {};
        entities.Attach(fresh, rec.comp);
        _grid.UpdateEntity(entities, fresh, DVec3 {-1.0, -1.0, -1.0});
    }
    return true;
}

} // namespace ZHLN::ALife
