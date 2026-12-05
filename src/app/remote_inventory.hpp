#pragma once
#include "core/runtime/program.hpp"
#include "reporting/remote.hpp"

namespace hive::app {
inline constexpr char remote_inventory_id[]="remote-inventory";
class RemoteInventory {
    QString name_;
    std::shared_ptr<Observation<workflows::InventoryMatch>> result_=std::make_shared<Observation<workflows::InventoryMatch>>();
    std::function<void(reporting::RemoteReply)> reply_;
public:
    RemoteInventory(QString name,std::function<void(reporting::RemoteReply)> reply);
    automation::Launch launch(std::shared_ptr<const game::InventorySource> source) const;
    void finish(QString reason);
};
reporting::RemoteChoices inventory_choices(QString term);
}
