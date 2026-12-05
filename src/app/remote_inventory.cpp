#include "remote_inventory.hpp"
#include "game/detection/item_menu.hpp"
#include "report_images.hpp"
#include <set>

namespace hive::app {
namespace {
class InventoryLookup final : public automation::Program {
    std::string name_;
    std::shared_ptr<const game::InventorySource> source_;
    std::shared_ptr<Observation<workflows::InventoryMatch>> result_;
public:
    InventoryLookup(std::string name,std::shared_ptr<const game::InventorySource> source,
        std::shared_ptr<Observation<workflows::InventoryMatch>> result)
        :name_(std::move(name)),source_(std::move(source)),result_(std::move(result)) {}
    automation::RunConfig config() const override { return {Time(65000),28,{},true,true}; }
    ActivityStatus activity_status() const override { return {"Looking up inventory",name_}; }
    automation::Step next(const automation::View& view) override {
        if (!view.completed_steps) return automation::InspectInventoryItem{{name_},source_,result_,false,false,false,true};
        if (result_->knowledge==Knowledge::absent) return automation::Done{"Item not found in inventory"};
        return automation::Done{result_->value.item.image?"Inventory item found":"Could not confirm the item in inventory"};
    }
};
}
RemoteInventory::RemoteInventory(QString name,std::function<void(reporting::RemoteReply)> reply)
    :name_(name.trimmed()),reply_(std::move(reply)) {
    if (name_.size()>80 || game::inventory_name(name_.toStdString()).empty())
        throw std::invalid_argument("Choose an inventory item or enter its full name");
}
automation::Launch RemoteInventory::launch(std::shared_ptr<const game::InventorySource> source) const {
    if (!source) throw std::runtime_error("Inventory capture is unavailable");
    return {remote_inventory_id,{automation::Permission::interact},std::make_unique<InventoryLookup>(name_.toStdString(),std::move(source),result_)};
}
void RemoteInventory::finish(QString reason) {
    reporting::RemoteReply reply{"Inventory · "+name_,std::move(reason)};
    if (result_->knowledge==Knowledge::present && result_->value.item.image) {
        const auto& item=result_->value.item;
        reply.title="Inventory · "+QString::fromStdString(item.name);
        reply.image=game_image(item.image);
    }
    reply_(std::move(reply));
}
reporting::RemoteChoices inventory_choices(QString term) {
    static const auto items=[] {
        std::set<std::string> result(game::shrine_items().begin(),game::shrine_items().end());
        result.insert(game::blender_recipes().begin(),game::blender_recipes().end());
        return result;
    }();
    reporting::RemoteChoices choices;
    for (const auto& item:items) {
        const auto label=QString::fromStdString(item);
        if (label.contains(term,Qt::CaseInsensitive)) choices.append({label,label});
    }
    return choices;
}
}
