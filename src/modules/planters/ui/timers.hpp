#pragma once
#include "modules/planters/account.hpp"
#include <QWidget>

namespace hive::features::planters {
QWidget* planter_timers(std::shared_ptr<Account> account,QWidget* parent);
void add_planter_timer_summary(std::shared_ptr<Account> account,QWidget* card);
}
