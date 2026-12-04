#pragma once
#include "materials.hpp"
#include <memory>

namespace hive::features::planters {
using WallTime = std::chrono::sys_time<Time>;
struct GrowthSample {
    WallTime observed;
    double fraction{};
    Time offline{};
    bool operator==(const GrowthSample&) const=default;
};
struct Plant {
    std::uint64_t id{};
    Stats stats;
    Phase phase{};
    WallTime placed, due;
    std::optional<GrowthSample> growth;
    Time offline{};
    std::string material;
    bool missing{};
    double growth_limit{}; // A harvest boundary chosen with the next placement.
};
double harvest_fraction(const Plant& plant);
double harvest_minimum_fraction(const Plant& plant);
double estimated_age(const Plant& plant,WallTime now);
WallTime ready_at(const Plant& plant);
struct Growth { std::string identity; double fraction{}; };
struct Intent {
    std::uint64_t ticket{};
    Operation operation{};
    Plant plant;
};
struct PlacementLimits {
    std::optional<std::size_t> capacity;
    std::set<std::string> occupied_fields;
};
std::size_t placement_capacity(const PlacementLimits& limits,std::size_t configured);
struct Ledger {
    std::uint64_t next_ticket{1};
    std::vector<Plant> plants;
    std::optional<Intent> pending;
    std::map<std::string,std::vector<double>> travel;
    std::map<std::string,WallTime> fields;
    MaterialHistory materials;
    PlacementLimits placement_limits;
    NectarPhases nectar_phases;
};
void validate(const Ledger& ledger);
bool exclude_offline(Ledger& ledger,WallTime begin,WallTime end);
std::string identity(const Stats& stats);
class Store {
public:
    virtual ~Store()=default;
    virtual std::optional<Ledger> load() const=0;
    virtual void save(const Ledger& ledger)=0;
};
class Controller {
public:
    explicit Controller(std::shared_ptr<Store> store,std::size_t capacity=3);
    Controller(const Controller&)=delete;
    Controller& operator=(const Controller&)=delete;
    const Ledger& ledger() const { return ledger_; }
    std::uint64_t place(const Assignment& assignment,const ObservationContext& context,WallTime wall,const Observation<Placements>& placements,bool attempt=false);
    std::uint64_t harvest(std::uint64_t plant,const ObservationContext& context,WallTime wall,const Observation<Placements>& placements,const Observation<Growth>& growth);
    Outcome observe(std::uint64_t ticket,const ObservationContext& context,WallTime wall,const Observation<Placements>& placements,
        const Observation<HarvestEvidence>& harvested={});
    void input_finished(std::uint64_t ticket,const ObservationContext& context);
    void recheck_placement(std::uint64_t ticket,const ObservationContext& context);
    void interrupt() noexcept;
    bool mark_missing(std::uint64_t plant);
    void record_occupied(const std::string& field);
    void reject_capacity(std::uint64_t ticket);
    void record_travel(const std::string& field,double seconds);
    void replan(const std::vector<Group>& groups,const NectarPhases& phases,const TravelTimes& travel,WallTime now,std::optional<double> growth_limit={});
    void exclude_offline(WallTime begin,WallTime end);
    void abandon_unstarted_placement(std::uint64_t ticket,WallTime wall);
    void reserve_unconfirmed();
private:
    std::shared_ptr<Store> store_;
    std::size_t capacity_;
    Ledger ledger_;
    std::optional<Transaction> transaction_;
    std::optional<WallTime> confirmed_at_;
    std::optional<WallTime> wall_;
    void clock(WallTime wall);
    void commit(Ledger next);
    void finish(bool present,WallTime wall);
    void baseline(const ObservationContext& context,const Observation<Placements>& placements,const std::string& present={}) const;
};
}
