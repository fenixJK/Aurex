#include "observations.hpp"
#include "updates.hpp"
#include "update_install.hpp"
#include <cstring>
#include <QIcon>
#include <QDialog>
#include "game/actions/field/movement_setup.hpp"
#include "game/detection/movement_buffs.hpp"
#include "builtins.hpp"
#include "native_modules.hpp"
#include "target_picker.hpp"
#include "modules/gathering/scripts.hpp"
#include "modules/shared/visit_cooldown_store.hpp"
#include "modules/planters/store.hpp"
#include "modules/planters/observations.hpp"
#include "game/detection/inventory.hpp"
#include "modules/quests/detection.hpp"
#include "core/session/session.hpp"
#include "game/actions/travel/localization.hpp"
#include "game/actions/hive/hive_setup.hpp"
#include "game/actions/travel/field_routes.hpp"
#include "game/detection/hive_view.hpp"
#include "game/detection/sprinkler_reference.hpp"
#include "game/detection/menus.hpp"
#include "game/detection/nectar.hpp"
#include "core/module_host/activity_policy.hpp"
#include "player_speed.hpp"
#include "local_data.hpp"
#include "modules/planters/ui/timers.hpp"
#include "equipment_settings.hpp"
#include "item_reserves.hpp"
#include "status_page.hpp"
#include "remote_settings.hpp"
#include "modules/accounts/page.hpp"
#include "remote_modules.hpp"
#include "remote_clip.hpp"
#include "remote_inventory.hpp"
#include "report_images.hpp"
#include <QTabWidget>
#include "extensions_ui.hpp"
#include "navigation.hpp"
#include "theme.hpp"
#include <QApplication>
#include <QMainWindow>
#include <QHBoxLayout>
#include <QGridLayout>
#include <QVBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QComboBox>
#include <QSpinBox>
#include <QCheckBox>
#include <QAbstractItemView>
#include <QStackedWidget>
#include <QMessageBox>
#include <QTimer>
#include <QSettings>
#include <QSignalBlocker>
#include <QLineEdit>
#include <QScrollArea>
#include <QScrollBar>
#include <QDateTime>
#include <QDir>
#include <QDesktopServices>
#include <QUrl>
#include <QScreen>
#include <QSysInfo>
#include <utility>
#include <set>

namespace {
QString q(const std::string& s) { return QString::fromStdString(s); }
QString state_name(hive::RunState state) {
    switch(state) {
    case hive::RunState::idle: return "Ready to configure";
    case hive::RunState::running: return "Running";
    case hive::RunState::paused: return "Paused";
    case hive::RunState::completed: return "Completed";
    case hive::RunState::stopped: return "Stopped";
    case hive::RunState::faulted: return "Needs attention";
    }
    return {};
}
QLabel* label(const QString& text, const char* role=nullptr) {
    auto result=new QLabel(text); result->setWordWrap(true);
    if (role) result->setObjectName(role);
    return result;
}
class ActivityPreview final : public QLabel {
    QString detail_;
    void elide() { setText(fontMetrics().elidedText(detail_,Qt::ElideRight,contentsRect().width())); }
public:
    ActivityPreview() {
        setObjectName("muted");
        setTextFormat(Qt::PlainText);
        setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);
    }
    void set_detail(const QString& detail) {
        setToolTip(detail);
        detail_=detail.simplified();
        elide();
    }
protected:
    void resizeEvent(QResizeEvent* event) override { QLabel::resizeEvent(event); elide(); }
};
enum class SetupStep { ready, permissions, move_speed, modules };

struct PermissionControls {
    QLabel* status{};
    QPushButton* action{};
    void set_allowed(bool allowed) const {
        const QString text=allowed?"Allowed":"Permission needed";
        if (status->text()==text) return;
        status->setText(text);
        action->setText(allowed?"Open Settings…":"Allow…");
        for (QWidget* control:{static_cast<QWidget*>(status),static_cast<QWidget*>(action)}) {
            control->setProperty("permission-needed",!allowed);
            control->style()->unpolish(control); control->style()->polish(control);
            control->update();
        }
    }
};

QWidget* card(QVBoxLayout* parent) {
    auto widget=new QWidget; widget->setObjectName("card"); parent->addWidget(widget); return widget;
}
class Window final : public QMainWindow {
    std::unique_ptr<hive::Desktop> desktop_=hive::make_desktop();
    hive::Session session_{*desktop_};
    hive::app::NativeModules native_modules_;
    std::shared_ptr<hive::automation::LandmarkNavigation> localization_;
    std::shared_ptr<hive::automation::HiveSetupResult> hive_setup_=std::make_shared<hive::automation::HiveSetupResult>();
    QSettings settings_;
    hive::app::Updates* updates_{};
    std::shared_ptr<hive::game::HiveConversion> conversion_=std::make_shared<hive::game::HiveConversion>();
    bool permissions_ready_{};
    std::shared_ptr<const hive::game::MovementSpeedSource> movement_speed_;
    std::uint64_t window_id_{};
    PermissionControls capture_permissions_, input_permissions_;
    QLabel *permission_note_{}, *state_{}, *action_{};
    QPushButton* pause_{};
    std::unique_ptr<hive::reporting::Discord> discord_;
    std::unique_ptr<hive::app::ClipRecorder> clips_;
    std::unique_ptr<hive::reporting::DiscordRemote> remote_;
    hive::app::ReportObservations report_observations_;
    hive::app::StatusPage* status_page_{};
    QTimer start_timer_;
    std::optional<hive::ClientRejoin> initial_join_;
    int countdown_{};
    unsigned focus_attempts_{};
    bool resuming_{}, resume_requested_{};
    std::optional<hive::automation::Launch> pending_feature_;
    std::optional<hive::app::RemoteInventory> inventory_lookup_;
    std::unique_ptr<hive::extensions::RoutineRun> routine_;
    QString last_status_,last_outcome_,last_failure_;
    QString last_action_failure_;
    std::set<QString> seen_observation_errors_;
    QString launch_error_;
    std::unique_ptr<hive::ExtensionsUi> extensions_;
    void log(const QString& message,bool alert=false) {
        status_page_->log(message);
        if (alert) discord_->error(message);
    }
    std::uint64_t selected() const { return window_id_; }
    void follow_window(const hive::SessionSnapshot& snapshot) {
        if (snapshot.status.state==hive::RunState::running && snapshot.window.id) window_id_=snapshot.window.id;
    }
    void refresh() {
        const auto available=desktop_->windows();
        const auto previous=std::find_if(available.begin(),available.end(),[this](const auto& w) { return w.id==window_id_; });
        const hive::Window* best=previous==available.end()?nullptr:&*previous;
        for (const auto& window:available) {
            if (previous!=available.end() && window.process!=previous->process) continue;
            if (!best || window.bounds.width*window.bounds.height>best->bounds.width*best->bounds.height) best=&window;
        }
        const auto id=best?best->id:0;
        window_id_=id;
        auto p=desktop_->permissions();
        permissions_ready_=p.capture && p.input;
        auto* next_permission=p.capture?input_permissions_.action:capture_permissions_.action;
        auto* focused=focusWidget();
        const bool advance_focus=p.capture!=p.input && focused && focused!=next_permission
            && focused->property("permission-needed").toBool();
        capture_permissions_.set_allowed(p.capture);
        input_permissions_.set_allowed(p.input);
        if (advance_focus) next_permission->setFocus(Qt::OtherFocusReason);
        if (permission_note_ && permission_note_->text()!=q(p.detail)) permission_note_->setText(q(p.detail));
    }
    void start_failed(const QString& reason) {
        start_timer_.stop(); initial_join_.reset(); routine_.reset(); pending_feature_.reset();
        if (inventory_lookup_) {
            finish_inventory_lookup(reason);
            log(reason);
            return;
        }
        launch_error_=reason; log(launch_error_,true);
    }
    void prepare_start() {
        if (updates_ && updates_->installing()) throw std::runtime_error("Wait for the app update to finish before starting.");
        hive_setup_->clear_join();
        refresh();
        const auto permissions=desktop_->permissions();
        if (!permissions.input || !permissions.capture) throw std::runtime_error(permissions.detail);
        initial_join_.reset(); focus_attempts_=0;
        QTimer::singleShot(100,this,[this] {
            if (!start_timer_.isActive()) return;
            try {
                refresh();
                if (selected()) desktop_->focus_client(desktop_->inspect(selected()).window);
                else for (const auto pid:desktop_->client_processes())
                    if (desktop_->focus_client_process(pid)) break;
            } catch (const std::exception& error) { start_failed(q(error.what())); }
        });
    }
    QString start_run() {
        if (start_timer_.isActive()) return "Already starting.";
        if (session_.status().state==hive::RunState::running) return "Already running.";
        if (session_.status().state==hive::RunState::paused) return "Paused. Use Resume to continue, or Stop before starting over.";
        if (!native_modules_.startup) throw std::runtime_error("Set your base move speed in Settings before starting");
        auto routine=extensions_->routine(session_,std::make_unique<hive::automation::FairActivityPolicy>(),
            hive::automation::Launch{"session-setup",{hive::automation::Permission::movement,hive::automation::Permission::interact},native_modules_.startup()});
        prepare_start(); routine_=std::move(routine); pending_feature_.reset(); launch_error_.clear(); resuming_=false;
        countdown_=3; start_timer_.start(1000); log("Starting routine in 3 seconds."); return "Starting in 3 seconds.";
    }
    QString stop_run() {
        if (clips_) clips_->cancel();
        if (remote_) remote_->cancel_commands();
        start_timer_.stop(); initial_join_.reset(); routine_.reset(); pending_feature_.reset(); launch_error_.clear(); session_.stop();
        finish_inventory_lookup("Inventory lookup stopped.");
        return "Stopped.";
    }
    void launch_feature(hive::automation::Launch launch) {
        const auto state=session_.status().state;
        if (start_timer_.isActive() || state==hive::RunState::running || state==hive::RunState::paused)
            throw std::runtime_error("Stop the current session before starting another operation");
        prepare_start();
        if (launch.module_id==hive::app::remote_inventory_id && !selected())
            throw std::runtime_error("Open Roblox before looking up an inventory item");
        launch_error_.clear(); routine_.reset(); pending_feature_=std::move(launch);
        resuming_=false; countdown_=3; start_timer_.start(1000);
        log("Starting in 3 seconds.");
    }
    void finish_inventory_lookup(QString reason) {
        if (auto lookup=std::exchange(inventory_lookup_,std::nullopt)) lookup->finish(std::move(reason));
    }
    QString pause_run() {
        if (start_timer_.isActive()) return "Still starting. Use Stop to cancel.";
        if (session_.status().state==hive::RunState::paused) return "Already paused.";
        if (session_.status().state!=hive::RunState::running) return "The macro is not running.";
        if (routine_) { routine_->request_pause(); return "Will pause after the current activity. Stop ends it immediately."; }
        session_.pause(); return "Paused.";
    }
    QString resume_run() {
        if (start_timer_.isActive()) return "Already starting.";
        if (routine_ && routine_->state()==hive::extensions::RoutineState::pausing) { routine_->cancel_pause(); return "Pending pause cancelled. Continuing."; }
        if (session_.status().state!=hive::RunState::paused) return "The macro is not paused.";
        prepare_start(); resuming_=true; countdown_=3; start_timer_.start(1000); log("Resuming in 3 seconds."); return "Resuming in 3 seconds.";
    }
    std::shared_ptr<const hive::Frame> current_game_frame() {
        auto frame=session_.latest_frame();
        const auto now=hive::monotonic_now();
        if (!frame || !frame->valid() || now<frame->captured || now-frame->captured>hive::Time(3000)) {
            const auto windows=desktop_->windows();
            auto found=std::find_if(windows.begin(),windows.end(),[this](const auto& window) { return window.id==selected(); });
            if (found==windows.end()) found=std::max_element(windows.begin(),windows.end(),[](const auto& a,const auto& b) {
                return a.bounds.width*a.bounds.height<b.bounds.width*b.bounds.height;
            });
            if (found!=windows.end()) frame=std::make_shared<hive::Frame>(desktop_->capture(found->id));
            else frame={};
        }
        return frame;
    }
    QList<hive::reporting::RemoteCommand> remote_commands() {
        using namespace hive::reporting;
        QList<RemoteCommand> commands{
            {"report","Generate the current report now",false,[this](const RemoteArguments&) {
                RemoteReply reply{"Current report"};
                reply.deferred=[report=discord_->preview_report()] {
                    RemoteReply result{"Current report"}; result.image=hive::reporting::render_report(report); return result;
                };
                return reply;
            }},
            {"diagnostics","Show current work, the last failure and a Roblox screenshot",false,[this](const RemoteArguments&) {
                const auto snapshot=session_.snapshot();
                RemoteReply reply{"Diagnostics",state_name(snapshot.status.state)};
                reply.fields={{"Aurex",QCoreApplication::applicationVersion()+" · "+QSysInfo::prettyProductName()},
                    {"Current work",snapshot.feature?q(snapshot.feature->message):QString("No active task")},
                    {"Last failure",last_action_failure_.isEmpty()?QString("None recorded this app session"):last_action_failure_},
                    {"Recent activity",status_page_->recent_log(8)}};
                reply.image=hive::app::game_image(current_game_frame());
                return reply;
            }},
            {"clip","Record a short silent clip; Roblox by default, or an explicitly selected screen",false,[this](const RemoteArguments& args) {
                const bool screen=args["view"].toString()=="screen";
                if (screen && !args.contains("screen")) throw std::invalid_argument("Select a screen number to record the desktop");
                if (screen && args["screen"].toString().toInt()<1) throw std::invalid_argument("Choose a screen from the screen list");
                if (!screen && args.contains("screen")) throw std::invalid_argument("Choose view: screen when selecting a screen number");
                hive::Window window;
                if (!screen) {
                    const auto windows=desktop_->windows();
                    auto found=std::find_if(windows.begin(),windows.end(),[this](const auto& item) { return item.id==selected(); });
                    if (found==windows.end() && windows.size()==1) found=windows.begin();
                    if (found==windows.end()) throw std::runtime_error("Select the Roblox window in Aurex before recording");
                    window=*found;
                }
                return clips_->record(window,args["seconds"].toInt(10),screen?args["screen"].toString().toInt():0);
            },{{"seconds","Clip length (default 10 seconds)",RemoteOptionType::integer,false,{},3,30},
               {"view","What to record (default Roblox)",RemoteOptionType::text,false,{"game","screen"},1,10},
               {"screen","Screen to record; required for desktop clips",RemoteOptionType::text,false,{},1,10,true}},
               [](const QString&,const RemoteArguments& args) {
                   RemoteChoices choices;const auto screens=QGuiApplication::screens();
                   for (int i=0;i<screens.size();++i) {
                       const auto label=QString("%1: %2 (%3×%4)").arg(i+1).arg(screens[i]->name()).arg(screens[i]->size().width()).arg(screens[i]->size().height());
                       if (label.contains(args["screen"].toString(),Qt::CaseInsensitive)) choices.append({label,QString::number(i+1)});
                   }
                   return choices;
               }},
            {"status","Show session, honey, backpack and nectar",false,[this](const RemoteArguments&) {
                auto reply=hive::reporting::status_reply(discord_->preview_report());
                if (start_timer_.isActive()) reply.description=resuming_?"Resuming…":"Starting…";
                return reply;
            }},
            {"nectar","Show all five nectars and their maintained floors",false,[this](const RemoteArguments&) {
                auto report=discord_->preview_report();std::optional<qint64> age;
                const auto snapshot=session_.snapshot();const hive::ObservationContext context{snapshot.window,snapshot.generation,hive::monotonic_now()};
                for(auto& gauge:report.snapshot.gauges)gauge.percent.reset();
                const auto reading=report_observations_.nectar();
                if(reading.has_value(context,hive::Time(5000))) {
                    age=(context.now-reading.captured).count();
                    for(int i=0;i<5 && i<report.snapshot.gauges.size();++i)report.snapshot.gauges[i].percent=reading.value.percent[i];
                }
                return nectar_reply(report,age);
            }},
            {"screenshot","Show Roblox or its honey and backpack counters",false,[this](const RemoteArguments& args) {
                RemoteReply reply{"Roblox"};
                auto frame=current_game_frame();
                reply.image=args["view"].toString()=="counters"?hive::app::resource_image(std::move(frame)):hive::app::game_image(std::move(frame));
                if (reply.image.isNull()) reply.description="No Roblox screenshot available. Check that Roblox is open and screen capture is allowed.";
                return reply;
            },{{"view","Screenshot area",RemoteOptionType::text,false,{"game","counters"},1,32}}},
            {"inventory","Find an item and show its inventory row while the macro is stopped",true,[this](const RemoteArguments& args) {
                RemoteReply reply{"Inventory"};
                reply.asynchronous=[this,name=args["item"].toString()](auto complete) {
                    if (inventory_lookup_) { complete({"Inventory","An inventory lookup is already running."}); return; }
                    hive::app::RemoteInventory lookup(name,std::move(complete));
                    launch_feature(lookup.launch(native_modules_.planters.inventory));
                    inventory_lookup_.emplace(std::move(lookup));
                };
                return reply;
            },{{"item","Inventory item name",RemoteOptionType::text,true,{},1,80,true}},
                [](const QString&,const RemoteArguments& args) { return hive::app::inventory_choices(args["item"].toString()); }},
            {"log","Show recent macro activity",false,[this](const RemoteArguments& args) {
                const auto recent=status_page_->recent_log(args["lines"].toInt(20));
                return RemoteReply{"Recent activity",recent.isEmpty()?QString("No activity yet."):recent};
            },{{"lines","Maximum recent lines to include",RemoteOptionType::integer,false,{},1,100}}},
            {"update","Install the latest stable release and restart Aurex; stops the macro",true,[this](const RemoteArguments&) {
                RemoteReply reply{"Update"};
                reply.asynchronous=[this](auto complete) {
                    updates_->install_remotely([this] { stop_run(); },[complete=std::move(complete)](QString message,std::function<void()> sent) {
                        RemoteReply result{"Update",std::move(message)}; result.after_send=std::move(sent); complete(std::move(result));
                    });
                };
                return reply;
            }},
            {"rejoin","Rejoin the configured server and restart the farming routine",true,[this](const RemoteArguments&) {
                if (updates_ && updates_->installing()) return RemoteReply{"Rejoin","An app update is in progress."};
                if (start_timer_.isActive()) return RemoteReply{"Rejoin","Already starting or rejoining."};
                if (!native_modules_.startup) throw std::runtime_error("Set your base move speed in Settings first");
                const auto permissions=desktop_->permissions();
                if (!permissions.capture || !permissions.input) throw std::runtime_error(permissions.detail);
                refresh();const auto old=selected()?desktop_->inspect(selected()).window:hive::Window{};
                stop_run();auto rejoin=session_.connect_client(hive::monotonic_now(),old);
                start_run();initial_join_=std::move(rejoin);
                status_page_->event({"Joining Bee Swarm",{}});
                return RemoteReply{"Rejoin","Rejoining the configured server, then restarting the routine."};
            }},
            {"start","Start the farming routine",true,[this](const RemoteArguments&) { return RemoteReply{"Start",start_run()}; }},
            {"pause","Pause after the current activity",true,[this](const RemoteArguments&) { return RemoteReply{"Pause",pause_run()}; }},
            {"resume","Resume the macro",true,[this](const RemoteArguments&) { return RemoteReply{"Resume",resume_run()}; }},
            {"stop","Stop the macro immediately",true,[this](const RemoteArguments&) { return RemoteReply{"Stop",stop_run()}; }}
        };
        for(auto command:hive::app::module_remote_commands(*extensions_)) {
            if(command.name=="help" || std::any_of(commands.begin(),commands.end(),[&](const auto& existing){return existing.name==command.name;})) {
                log("Module command name conflicts with an application command: "+command.name);continue;
            }
            commands.append(std::move(command));
        }
        return commands;
    }

public:
    explicit Window(const QString& data):settings_(QDir(data).filePath("settings.json"),hive::app::json_settings_format()) {
        setWindowTitle(QGuiApplication::applicationDisplayName());
        setFixedSize(820,590);
        setWindowFlag(Qt::WindowMaximizeButtonHint,false);
        setWindowFlag(Qt::WindowFullscreenButtonHint,false);
        auto root=new QWidget; auto shell=new QHBoxLayout(root); shell->setContentsMargins(0,0,0,0); shell->setSpacing(0); setCentralWidget(root);
        auto sidebar=new QWidget; sidebar->setObjectName("sidebar"); sidebar->setFixedWidth(140); auto side=new QVBoxLayout(sidebar); side->setContentsMargins(10,16,10,10);
        side->addWidget(label(QGuiApplication::applicationDisplayName(),"brand"));  side->addSpacing(10);
        auto navigation=new hive::Navigation; navigation->addItems({"Settings"}); side->addWidget(navigation,1);  shell->addWidget(sidebar);
        updates_=new hive::app::Updates(this,[this] {
            const auto state=session_.status().state;
            return start_timer_.isActive() || state==hive::RunState::running || state==hive::RunState::paused;
        });
        side->addWidget(updates_->version_row());
        auto workspace=new QWidget; auto workspace_layout=new QVBoxLayout(workspace); workspace_layout->setContentsMargins(0,0,0,0); workspace_layout->setSpacing(0);
        auto pages=new QStackedWidget; workspace_layout->addWidget(pages,1); shell->addWidget(workspace,1);
        auto session_bar=new QWidget; session_bar->setObjectName("session-bar"); auto bar=new QHBoxLayout(session_bar); bar->setContentsMargins(16,8,16,8); bar->setSpacing(8);
        auto summary=new QVBoxLayout; summary->setSpacing(2);
        state_=label("Ready","title"); state_->setWordWrap(false); summary->addWidget(state_);
        auto preview=new ActivityPreview; summary->addWidget(preview);
        bar->addLayout(summary,1);
        action_=label({},"muted"); action_->setTextFormat(Qt::PlainText);
        const auto reserve_button_width=[](QPushButton& button,const QStringList& labels) {
            const auto initial=button.text();
            int width=0;
            for (const auto& label:labels) {
                button.setText(label);
                width=std::max(width,button.sizeHint().width());
            }
            button.setText(initial);
            button.setFixedWidth(width);
        };
        pause_=new QPushButton("Pause"); reserve_button_width(*pause_,{"Pause","Pause after task","Cancel pause","Resume"}); pause_->setEnabled(false);
        auto stop=new QPushButton("Stop · Esc"); stop->setObjectName("stop"); stop->setEnabled(false);
        auto start_macro=new QPushButton("Start macro"); start_macro->setObjectName("primary");
        reserve_button_width(*start_macro,{"Start macro","Choose modules…","Set permissions…","Set move speed…"}); start_macro->setEnabled(false);
        bar->addWidget(start_macro); bar->addWidget(pause_); bar->addWidget(stop); workspace_layout->addWidget(session_bar);
        auto player_speed=new hive::app::PlayerSpeed(settings_);
        auto settings_body=new QWidget; pages->addWidget(settings_body);
        auto setup=new QVBoxLayout(settings_body); setup->setContentsMargins(16,14,16,12); setup->setSpacing(8);
        setup->addWidget(label("Settings","heading"));
        auto core_tabs=new QTabWidget; setup->addWidget(core_tabs,1);
        const auto settings_tab=[core_tabs](const QString& name) {
            auto scroll=new QScrollArea; scroll->setWidgetResizable(true); core_tabs->addTab(scroll,name);
            auto body=new QWidget; scroll->setWidget(body);
            auto layout=new QVBoxLayout(body); layout->setContentsMargins(0,6,4,2); layout->setSpacing(8);
            return layout;
        };
        auto player_page=settings_tab("Player && equipment");
        auto connection_page=settings_tab("Connection");
        native_modules_.accounts=std::make_shared<hive::features::accounts::Controller>(hive::features::accounts::Credentials{
            [this](const std::string& key) { return settings_.value("accounts/"+q(key)).toString(); },
            [this](const std::string& key,const QString& value) {
                if(value.isEmpty())settings_.remove("accounts/"+q(key));
                else settings_.setValue("accounts/"+q(key),value);
                settings_.sync();
                if(settings_.status()!=QSettings::NoError)throw std::runtime_error("Could not save Alt Sync settings.");
            }
        });
        native_modules_.accounts->suggested_server=[this] { return settings_.value("recovery/serverLink").toString(); };
        auto speed_card=new QVBoxLayout(card(player_page)); speed_card->setContentsMargins(10,10,10,10); speed_card->addWidget(player_speed);
        auto equipment=new hive::app::EquipmentSettings(settings_);
        native_modules_.sprinklers=equipment->sprinklers();
        conversion_->configure(equipment->conversion()); session_.configure_conversion(conversion_);
        auto connection=new QVBoxLayout(card(connection_page)); connection->setContentsMargins(10,10,10,10);
        connection->addWidget(label("Roblox permissions","title"));
        auto permission_grid=new QGridLayout;
        permission_grid->setHorizontalSpacing(12); permission_grid->setVerticalSpacing(6);
        permission_grid->setColumnStretch(0,1);
        connection->addLayout(permission_grid);
        const auto permission_row=[permission_grid](int row,const QString& name,const QString& id) {
            permission_grid->addWidget(label(name),row,0);
            auto status=label({},"permission-status"); status->setAccessibleName(name+" status");
            status->setWordWrap(false);
            permission_grid->addWidget(status,row,1);
            auto action=new QPushButton("Open Settings…");
            action->setObjectName(id); action->setAccessibleName(name+" settings");
            action->setCursor(Qt::PointingHandCursor);
            action->setMinimumWidth(action->sizeHint().width());
            permission_grid->addWidget(action,row,2);
            return PermissionControls{status,action};
        };
#ifdef Q_OS_MACOS
        capture_permissions_=permission_row(0,"Screen Recording","screen-permission");
        input_permissions_=permission_row(1,"Accessibility","input-permission");
#else
        capture_permissions_=permission_row(0,"Screen capture","screen-permission");
        input_permissions_=permission_row(1,"Input control","input-permission");
        capture_permissions_.action->hide(); input_permissions_.action->hide();
        permission_note_=label({},"muted"); connection->addWidget(permission_note_);
#endif
        auto* screen_permission=capture_permissions_.action;
        auto* input_permission=input_permissions_.action;
        auto hive_settings=new QVBoxLayout(card(player_page));
        hive_settings->addWidget(label("Hive & travel","title"));
        auto existing_hive=new QComboBox;
        for (int slot=1;slot<=6;++slot) existing_hive->addItem(QString("Slot %1").arg(slot),slot);
        existing_hive->setObjectName("hive-slot");
        existing_hive->setSizeAdjustPolicy(QComboBox::AdjustToContents);
        existing_hive->setSizePolicy(QSizePolicy::Maximum,QSizePolicy::Fixed);
        existing_hive->setCurrentIndex(std::clamp(settings_.value("game/existingHive",1).toInt(),1,6)-1);
        auto hive_row=new QHBoxLayout; hive_row->setSpacing(8);
        auto hive_label=new QLabel("Hive slot"); hive_label->setBuddy(existing_hive);
        hive_row->addWidget(hive_label); hive_row->addWidget(existing_hive); hive_row->addSpacing(12);
        auto bee_count=new QSpinBox; bee_count->setObjectName("bee-count"); bee_count->setRange(0,50);
        bee_count->setSizePolicy(QSizePolicy::Maximum,QSizePolicy::Fixed);
        bee_count->setKeyboardTracking(false); bee_count->setValue(std::clamp(settings_.value("game/beeCount",50).toInt(),0,50));
        auto bees_label=new QLabel("Bee count"); bees_label->setBuddy(bee_count);
        hive_row->addWidget(bees_label); hive_row->addWidget(bee_count); hive_row->addSpacing(12);
        auto use_cannon=new QCheckBox("Cannon + glider"); use_cannon->setObjectName("use-cannon");
        use_cannon->setToolTip("Use unlocked cannons and an equipped glider for travel and returns. Bee count still limits which zones you can visit.");
        use_cannon->setChecked(settings_.value("game/useCannon",true).toBool()); hive_row->addWidget(use_cannon); hive_row->addStretch();
        hive_settings->addLayout(hive_row);
        native_modules_.travel_access={unsigned(bee_count->value()),use_cannon->isChecked()};
        connect(existing_hive,&QComboBox::currentIndexChanged,this,[this,existing_hive] {
            hive_setup_->reset(); settings_.setValue("game/existingHive",existing_hive->currentData().toInt());
        });
        player_page->addWidget(equipment);
        player_page->addWidget(hive::app::item_reserves(settings_,native_modules_.stock,player_page->parentWidget()),0,Qt::AlignLeft);
        auto hotbar_warning=label({},"muted"); hotbar_warning->hide(); player_page->addWidget(hotbar_warning);
        player_page->addStretch();
        auto recovery_settings=new QVBoxLayout(card(connection_page));
        recovery_settings->addWidget(label("Private server link","title"));
        auto server_link=new QLineEdit(settings_.value("recovery/serverLink").toString());
        server_link->setPlaceholderText("Leave empty to join a public server");
        server_link->setMaxLength(2048); recovery_settings->addWidget(server_link);
        auto reconnect_row=new QHBoxLayout;
        reconnect_row->addWidget(new QLabel("Scheduled reconnect"));
        auto reconnect_hours=new QComboBox; reconnect_hours->setObjectName("reconnect-hours"); reconnect_hours->addItem("Off",0);
        for (int hours:{1,2,3,4,6,8,12,24}) reconnect_hours->addItem(hours==1?"Every hour":QString("Every %1 hours").arg(hours),hours);
        reconnect_hours->setCurrentIndex(std::max(0,reconnect_hours->findData(settings_.value("recovery/hours",0).toInt())));
        auto reconnect_minute=new QSpinBox; reconnect_minute->setObjectName("reconnect-minute"); reconnect_minute->setRange(0,59); reconnect_minute->setPrefix("Minute ");
        reconnect_minute->setKeyboardTracking(false); reconnect_minute->setValue(settings_.value("recovery/minute",0).toInt());
        reconnect_minute->setToolTip("Minute after the hour. Multi-hour schedules align to midnight UTC. Reconnect waits for the current activity to yield.");
        reconnect_minute->setEnabled(reconnect_hours->currentData().toInt()>0);
        reconnect_row->addWidget(reconnect_hours); reconnect_row->addWidget(reconnect_minute); reconnect_row->addStretch(); recovery_settings->addLayout(reconnect_row);
        session_.configure_rejoin_schedule(reconnect_hours->currentData().toInt(),reconnect_minute->value());
        const auto save_reconnect=[this,reconnect_hours,reconnect_minute] {
            try {
                session_.configure_rejoin_schedule(reconnect_hours->currentData().toInt(),reconnect_minute->value());
                settings_.setValue("recovery/hours",reconnect_hours->currentData()); settings_.setValue("recovery/minute",reconnect_minute->value());
            } catch (const std::exception&) {
                const QSignalBlocker hours_block(reconnect_hours),minute_block(reconnect_minute);
                reconnect_hours->setCurrentIndex(std::max(0,reconnect_hours->findData(settings_.value("recovery/hours",0).toInt())));
                reconnect_minute->setValue(settings_.value("recovery/minute",0).toInt());
            }
            reconnect_minute->setEnabled(reconnect_hours->currentData().toInt()>0);
        };
        connect(reconnect_hours,&QComboBox::currentIndexChanged,this,save_reconnect);
        connect(reconnect_minute,&QSpinBox::valueChanged,this,save_reconnect);
        auto recovery_error=label({},"muted"); recovery_error->hide(); recovery_settings->addWidget(recovery_error);
        try { session_.configure_rejoin(hive::game::JoinTarget(server_link->text().trimmed().toStdString())); }
        catch (const std::exception& error) { recovery_error->setText(q(error.what())); recovery_error->show(); }
        connect(server_link,&QLineEdit::editingFinished,this,[this,server_link,recovery_error] {
            try {
                const auto link=server_link->text().trimmed();
                session_.configure_rejoin(hive::game::JoinTarget(link.toStdString()));
                settings_.setValue("recovery/serverLink",link); server_link->setText(link); recovery_error->hide();
            } catch (const std::exception& error) {
                server_link->setText(settings_.value("recovery/serverLink").toString());
                QMessageBox::warning(this,"Rejoin server",q(error.what()));
            }
        });
        connection_page->addStretch();
        auto status_body=new QWidget;
        auto status_page=new QVBoxLayout(status_body); status_page->setContentsMargins(16,14,16,12); status_page->setSpacing(8);
        status_page->addWidget(label("Status","heading"));
        auto now_card=new QWidget; now_card->setObjectName("card");
        auto current_activity=new QVBoxLayout(now_card); current_activity->setContentsMargins(10,8,10,8);
        auto now_title=label("Now","title");
        current_activity->addWidget(now_title);
        current_activity->addWidget(action_);
        auto status_setup=new QPushButton; status_setup->setObjectName("status-setup"); status_setup->hide();
        current_activity->addWidget(status_setup,0,Qt::AlignLeft);
        pages->addWidget(status_body); navigation->addItem("Status");

        const auto report_frame=[this]() -> std::shared_ptr<const hive::Frame> {
            const auto frame=session_.latest_frame(); const auto snapshot=session_.snapshot();
            if (!frame || !frame->valid() || frame->window.id!=snapshot.window.id || frame->window.process!=snapshot.window.process
                || frame->window.bounds!=snapshot.window.bounds || frame->captured>snapshot.now || snapshot.now-frame->captured>hive::Time(3000)) return {};
            return frame;
        };
        discord_=std::make_unique<hive::reporting::Discord>([this] {
            const auto snapshot=session_.snapshot();
            return report_observations_.snapshot(snapshot,session_.observations(),state_->text(),
                snapshot.feature?q(snapshot.feature->activity_label):action_->text(),extensions_?extensions_->module_reports():std::vector<hive::extensions::ModuleReport>{});
        },[report_frame] { return hive::app::game_image(report_frame()); });
        discord_->set_live_image_source([report_frame] { return hive::app::resource_image(report_frame()); });
        status_page_=new hive::app::StatusPage(settings_,*discord_,nullptr,QDir(data).filePath("activity.log")); status_page->addWidget(status_page_,1);
        status_page_->add_activity_summary(now_card);
        navigation->on_selected=[pages](int index) { pages->setCurrentIndex(index); };
        navigation->setCurrentRow(0);
        auto bundled=QCoreApplication::applicationDirPath()+"/extensions";
#ifdef Q_OS_MACOS
        bundled=QCoreApplication::applicationDirPath()+"/../Resources/extensions";
#endif
        const auto pattern_folder=QDir(data).filePath("patterns");
        const auto read_patterns=[this,pattern_folder] {
            const auto path=QFileInfo(pattern_folder).filesystemFilePath();
            for (const auto& error:hive::features::gathering::install_default_patterns(path)) log(q("Pattern: "+error));
            auto files=hive::features::gathering::read_pattern_files(path);
            for (const auto& error : files.errors) log(q("Pattern: "+error));
            return std::move(files.presets);
        };
        native_modules_.patterns=read_patterns();
        const auto movement_folder=QDir(data).filePath("movement");
        native_modules_.movement=std::make_shared<hive::movement::Library>(QFileInfo(movement_folder).filesystemFilePath());

        auto pattern_buttons=new QHBoxLayout;
        auto open_patterns=new QPushButton("Open pattern folder");
        auto reload_patterns=new QPushButton("Reload patterns");
        auto open_movement=new QPushButton("Open movement folder");
        pattern_buttons->addWidget(open_patterns); pattern_buttons->addWidget(open_movement); pattern_buttons->addWidget(reload_patterns); pattern_buttons->addStretch();
        connect(open_movement,&QPushButton::clicked,this,[this,movement_folder] {
            if (!QDesktopServices::openUrl(QUrl::fromLocalFile(movement_folder))) log("Could not open the movement folder.");
        });
        auto customization_page=settings_tab("Customization");
        customization_page->addLayout(pattern_buttons); customization_page->addStretch();
        hive::app::add_page_reveal(core_tabs);
        connect(open_patterns,&QPushButton::clicked,this,[this,pattern_folder] {
            if (!QDir().mkpath(pattern_folder) || !QDesktopServices::openUrl(QUrl::fromLocalFile(pattern_folder)))
                log("Could not open the pattern folder.");
        });
        const auto cooldowns=[&](const char* file) {
            const auto path=QDir(data).filePath(file);
            const auto saved_path=QFileInfo(path).filesystemFilePath();
            return std::make_shared<hive::features::visits::Cooldowns>(hive::features::visits::cooldown_file_store(saved_path),
                [] { return std::chrono::time_point_cast<hive::Time>(std::chrono::system_clock::now()); });
        };
        native_modules_.quests.cooldowns=cooldowns("quest-cooldowns.json");
        native_modules_.collection.cooldowns=cooldowns("collection-cooldowns.json");
        const auto item_orders_file=QDir(data).filePath("collection-orders.json");
        const auto item_orders_path=QFileInfo(item_orders_file).filesystemFilePath();
        native_modules_.collection.item_orders=std::make_shared<hive::features::collection::ItemOrders>(hive::features::collection::item_order_file_store(item_orders_path));
        native_modules_.combat.cooldowns=cooldowns("combat-cooldowns.json");
        const auto planter_file=QDir(data).filePath("planters.json");
        const auto planter_path=QFileInfo(planter_file).filesystemFilePath();
        native_modules_.planters.account=std::make_shared<hive::features::planters::Account>(hive::features::planters::file_store(planter_path));
        native_modules_.planters.clock=[] { return std::chrono::time_point_cast<hive::Time>(std::chrono::system_clock::now()); };
        native_modules_.planters.context=[this] {
            const auto snapshot=session_.snapshot();
            return hive::ObservationContext{snapshot.window,snapshot.generation,hive::monotonic_now()};
        };
        native_modules_.quests.fields=hive::features::quests::default_fields();
        auto inventory_requests=std::make_shared<hive::game::InventoryRequests>();
        auto detectors=hive::app::game_detectors(inventory_requests);
        detectors.push_back({"quest-cards",hive::features::quests::desktop_detector(native_modules_.quests.fields),hive::Time(750),hive::game::DetectionMode::text,true});
        auto channels=session_.configure_detectors(std::move(detectors));
        report_observations_.configure(channels);
        native_modules_.buffs=channels.at("buff-upkeep");
        native_modules_.field_boosts=channels.at("field-boosts");
        native_modules_.guiding=channels.at("guiding-activation");
        native_modules_.passives=channels.at("passive-counters");
        session_.configure_hotbar(native_modules_.boosting);
        native_modules_.planters.inventory=hive::game::inventory_source(channels.at("inventory"),inventory_requests,native_modules_.stock);
        native_modules_.planters.harvest_prompt=hive::game::landmark_source(channels.at("planter-harvest"),"interaction.prompt");
        native_modules_.planters.observations=hive::features::planters::observed_source(
            hive::game::nectar_source(channels.at("nectar")),
            native_modules_.planters.harvest_prompt,
            hive::game::landmark_source(channels.at("planter-presence"),"planter.present"),
            hive::game::landmark_source(channels.at("planter-presence"),"planter.growth-bar"));
        const auto sprinkler_references=channels.at("sprinkler-reference");
        const auto spawn_view=hive::game::landmark_source(channels.at("spawn-view"),"spawn.reference");
        const auto hive_slots=hive::game::hive_slots_source(channels.at("hive-slots"));
        const auto hive_proximity=hive::game::landmark_source(channels.at("navigation-landmarks"),"hive.proximity");
        const auto hive_reference=hive::game::hive_reference_source(channels.at("hive-view"));
        native_modules_.transport_prompt=hive::game::landmark_source(channels.at("interaction-prompt"),"interaction.prompt");
        localization_=std::make_shared<hive::automation::LandmarkNavigation>(channels.at("navigation-landmarks"));
        native_modules_.blooms=channels.at("blooms");
        native_modules_.quests.inventory=native_modules_.planters.inventory;
        native_modules_.quests.hive_view=channels.at("hive-view");
        native_modules_.quests.conversation=hive::game::conversation_source(channels.at("npc-conversation"));
        native_modules_.quests.observations=hive::features::quests::detection_source(channels.at("quest-cards"));
        native_modules_.quests.browser=hive::features::quests::browser_source(channels.at("quest-cards"));
        native_modules_.navigation.perception=hive::automation::hive_navigation(localization_,hive_setup_);
        const hive::app::HiveSources hive_sources{hive_slots,spawn_view,hive_reference,hive_proximity,hive_setup_,hive::game::respawn_source(channels.at("respawn-menu")),[existing_hive] { return existing_hive->currentData().toUInt(); },native_modules_.movement,
            hive::game::landmark_source(channels.at("spawn-direction"),"spawn.direction")};
        const auto configure_connection=[this,hive_sources](std::optional<double> speed) {
            const auto reconnect=[hive_sources,speed](hive::automation::ReconnectStart start) {
                auto options=hive_sources.options(speed.value_or(28)); options.existing_slot=0;
                return hive::automation::reconnect_to_hive(hive_sources.slot_source,hive_sources.spawn,
                    hive_sources.reference,hive_sources.proximity,options,start);
            };
            session_.configure_connection_recovery(
                [reconnect] { return reconnect(hive::automation::ReconnectStart::request); },
                [reconnect] { return reconnect(hive::automation::ReconnectStart::loading); });
        };
        configure_connection(player_speed->base_speed());
        native_modules_.screen_reference=hive::game::sprinkler_reference_source(sprinkler_references);
        native_modules_.movement_setup=[] { return hive::automation::prepare_movement(); };
        native_modules_.collection.memory=channels.at("memory-board");
        native_modules_.collection.daylight=channels.at("daylight");
        native_modules_.collection.inventory=native_modules_.planters.inventory;
        native_modules_.collection.item_menus=channels.at("item-menu");
        native_modules_.combat.vicious=channels.at("vicious");
        const auto enemy_observations=channels.at("enemies");
        hive::app::configure_travel_modules(native_modules_,player_speed->base_speed(),hive_sources,enemy_observations);
        const auto movement_buffs=channels.at("movement-buffs");
        if (const auto base=player_speed->base_speed()) movement_speed_=hive::game::movement_speed_source(movement_buffs,*base);
        session_.configure_speed(movement_speed_);
        if (native_modules_.navigation.routes) session_.configure_navigation(native_modules_.navigation);
        const auto modules_row=navigation->count();
        extensions_=std::make_unique<hive::ExtensionsUi>(navigation,pages,bundled,data+"/extensions",data+"/extension-settings.json",[this] {
            const auto state=session_.status().state;
            return updates_->installing() || start_timer_.isActive() || state==hive::RunState::running || state==hive::RunState::paused;
        },[this](hive::extensions::Host& host) {
            session_.configure_server_requests(host.request_source());
            hive::extensions::register_builtin_modules(host);
            hive::app::register_native_modules(host,native_modules_);
        },[this](const std::string& id,const std::string& reason) {
            const auto message=extensions_->feature_name(id)+" unavailable · "+q(reason);
            log(message); discord_->notice(message);
            if (pending_feature_ && pending_feature_->module_id==id) { pending_feature_.reset(); start_timer_.stop(); }
            session_.stop_feature(id,reason);
        },[this](const std::string& id,QWidget* parent)->QWidget* {
            if (id!="hive.native-planters") return nullptr;
            return hive::features::planters::planter_timers(native_modules_.planters.account,parent);
        },[this](hive::automation::Launch launch) { launch_feature(std::move(launch)); },[this](const std::string& prompt) -> std::optional<hive::WindowPoint> {
            refresh();
            if (!selected()) throw std::runtime_error("Open Roblox with the target visible first");
            if (!desktop_->permissions().capture) throw std::runtime_error("Screen capture permission is required");
            return hive::app::pick_window_point(*desktop_,desktop_->inspect(selected()).window,QString::fromStdString(prompt),this);
        },[this](const std::string& id,const std::map<std::string,QWidget*>& sections,QWidget* parent)->QWidget* {
            return id=="hive.native-accounts"?new hive::features::accounts::Page(native_modules_.accounts,parent,sections):nullptr;
        });
        const auto update_hotbar=[this,equipment] {
            const auto sprinkler=equipment->sprinklers();
            extensions_->set_shared_hotbar(sprinkler.equipment=="None"?std::vector<hive::extensions::HotbarUse>{}:std::vector<hive::extensions::HotbarUse>{{sprinkler.slot,"Sprinkler","Sprinkler"}});
        };
        extensions_->shared_hotbar_warning=[hotbar_warning](const QString& warning) { hotbar_warning->setText(warning); hotbar_warning->setVisible(!warning.isEmpty()); };
        update_hotbar();
        player_speed->on_changed=[this,player_speed,bee_count,use_cannon,equipment,hive_sources,enemy_observations,movement_buffs,configure_connection,update_hotbar] {
            bool navigation_changed=false;
            try {
                const auto state=session_.status().state;
                if (start_timer_.isActive() || state==hive::RunState::running || state==hive::RunState::paused)
                    throw std::runtime_error("Stop the session before changing movement speed");
                extensions_->apply_settings();
                auto updated=native_modules_;
                updated.travel_access={unsigned(bee_count->value()),use_cannon->isChecked()};
                updated.sprinklers=equipment->sprinklers();
                hive::app::configure_travel_modules(updated,player_speed->base_speed(),hive_sources,enemy_observations);
                session_.configure_navigation(updated.navigation.routes?updated.navigation:hive::automation::NavigationServices{});
                navigation_changed=true;
                const auto base=player_speed->base_speed();
                auto speed=base?hive::game::movement_speed_source(movement_buffs,*base):nullptr;
                session_.configure_speed(speed);
                extensions_->replace_providers([&](hive::extensions::Host& host) {
                    hive::extensions::register_builtin_modules(host);
                    hive::app::register_native_modules(host,updated);
                });
                configure_connection(base);
                conversion_->configure(equipment->conversion());
                settings_.setValue("game/beeCount",bee_count->value()); settings_.setValue("game/useCannon",use_cannon->isChecked());
                movement_speed_=std::move(speed); native_modules_=std::move(updated); routine_.reset(); hive_setup_->reset(); update_hotbar();
                return true;
            } catch (const std::exception& e) {
                if (navigation_changed) {
                    session_.configure_navigation(native_modules_.navigation.routes?native_modules_.navigation:hive::automation::NavigationServices{});
                    session_.configure_speed(movement_speed_);
                }
                launch_error_=q(e.what()); log(launch_error_,true); return false;
            }
        };
        const auto update_travel=[this,player_speed,bee_count,use_cannon] {
            if (player_speed->on_changed()) return;
            const QSignalBlocker bees_block(bee_count),cannon_block(use_cannon);
            bee_count->setValue(int(native_modules_.travel_access.bees)); use_cannon->setChecked(native_modules_.travel_access.cannon);
        };
        connect(bee_count,&QSpinBox::valueChanged,this,update_travel);
        connect(use_cannon,&QCheckBox::toggled,this,update_travel);
        equipment->on_changed=[this,player_speed,equipment] {
            const auto sprinkler=equipment->sprinklers();
            if (sprinkler.equipment!=native_modules_.sprinklers.equipment || sprinkler.slot!=native_modules_.sprinklers.slot) return player_speed->on_changed();
            conversion_->configure(equipment->conversion()); return true;
        };
        connect(reload_patterns,&QPushButton::clicked,this,[this,player_speed,read_patterns] {
            try {
                auto previous=native_modules_.patterns; native_modules_.patterns=read_patterns();
                if (player_speed->on_changed()) log("Patterns reloaded.");
                else native_modules_.patterns=std::move(previous);
            } catch(const std::exception& error) { log(q(error.what()),true); }
        });
        const auto setup_step=[this] {
            if (!permissions_ready_) return SetupStep::permissions;
            if (!native_modules_.startup) return SetupStep::move_speed;
            if (extensions_->enabled_features().isEmpty()) return SetupStep::modules;
            return SetupStep::ready;
        };
        const auto open_setup=[this,pages,navigation,modules_row,settings_body,core_tabs,player_speed,screen_permission,input_permission](SetupStep step) {
            if (step==SetupStep::modules) {
                navigation->setCurrentRow(modules_row);
                return true;
            }
            if (step==SetupStep::permissions || step==SetupStep::move_speed) {
                navigation->setCurrentRow(pages->indexOf(settings_body));
                core_tabs->setCurrentIndex(step==SetupStep::permissions?1:0);
                static_cast<QScrollArea*>(core_tabs->currentWidget())->verticalScrollBar()->setValue(0);
                QWidget* target=step==SetupStep::move_speed?static_cast<QWidget*>(player_speed):
                    desktop_->permissions().capture?input_permission:screen_permission;
                target->setFocus(Qt::OtherFocusReason);
                return true;
            }
            return false;
        };
        connect(status_setup,&QPushButton::clicked,this,[setup_step,open_setup] { open_setup(setup_step()); });
        connect(start_macro,&QPushButton::clicked,this,[this,setup_step,open_setup] {
            if (open_setup(setup_step())) return;
            try { start_run(); }
            catch (const std::exception& e) { launch_error_=q(e.what()); log(launch_error_,true); }
        });
        connect(screen_permission,&QPushButton::clicked,this,[this] { desktop_->request_capture_permission(); refresh(); });
        connect(input_permission,&QPushButton::clicked,this,[this] { desktop_->request_input_permission(); refresh(); });
        connect(stop,&QPushButton::clicked,this,[this] { stop_run(); });
        connect(pause_,&QPushButton::pressed,this,[this] { resume_requested_=pause_->text()=="Resume"; });
        connect(pause_,&QPushButton::clicked,this,[this] {
            try {
                if (resume_requested_ || (routine_ && routine_->state()==hive::extensions::RoutineState::pausing)) resume_run();
                else pause_run();
            } catch (const std::exception& e) { session_.stop(); log(q(e.what()),true); }
        });
        clips_=std::make_unique<hive::app::ClipRecorder>([this] { return session_.latest_frame(); });
        remote_=std::make_unique<hive::reporting::DiscordRemote>(remote_commands());
        remote_->on_cancel_work=[this] {
            clips_->cancel();
            if (inventory_lookup_) {
                inventory_lookup_.reset(); start_timer_.stop(); pending_feature_.reset();
                session_.stop("Inventory lookup cancelled");
            }
        };
        extensions_->remote_activity=[this](const QString& message) { log(message); discord_->activity(message); };
        remote_->retire_commands({"actions","action","set","enable","disable","order","modules","module","focus","buffs",
            "royal-jelly","ssa","blender-restart","shrine-restart","planter-check","planter-timers","gather","collect"});
        extensions_->commands_changed=[this] {
            try { remote_->set_commands(remote_commands()); }
            catch(const std::exception& e) { log("Could not update Discord commands: "+q(e.what())); }
        };
        status_page_->add_remote(new hive::app::RemoteSettingsPage(settings_,*remote_,nullptr,status_page_->discord_user(),[this](const hive::reporting::RemoteSettings& value) {
            status_page_->use_bot(value.enabled?std::optional(hive::reporting::BotDestination{value.token,value.channel}):std::nullopt);
        }));
        connect(&start_timer_,&QTimer::timeout,this,[this] {
            if(countdown_>0 && --countdown_>0) return;
            try {
                if (!initial_join_) {
                    const auto previous=selected();
                    refresh();
                    if (selected() && selected()!=previous) {
                        const auto window=desktop_->inspect(selected()).window;
                        if (!desktop_->focus_client(window)) throw std::runtime_error("Could not focus the Roblox window");
                        if (++focus_attempts_>8) throw std::runtime_error("Roblox did not come to the foreground");
                        return;
                    }
                    if (!selected()) {
                        if (inventory_lookup_) throw std::runtime_error("Roblox closed before the inventory lookup");
                        initial_join_.emplace(session_.connect_client(hive::monotonic_now()));
                        status_page_->event({"Joining Bee Swarm",{}});
                    }
                }
                if(initial_join_) {
                    const auto check=desktop_->inspect(selected());
                    if(check.escape_down) throw std::runtime_error("Emergency stop");
                    if(!check.input_allowed || !desktop_->permissions().capture) throw std::runtime_error("Game permissions are required before joining");
                    const auto window=initial_join_->update(*desktop_,hive::monotonic_now());
                    if(!window) return;
                    window_id_=window->id; initial_join_.reset();
                    session_.client_joined(*window,hive::monotonic_now());
                    hive_setup_->joined(*window,hive::monotonic_now());
                }
                auto snapshot=desktop_->inspect(selected());
                if (!snapshot.input_allowed) throw std::runtime_error("Input permission is required before starting");
                if (!snapshot.focused) {
                    if (!snapshot.window.id || !desktop_->focus_client(snapshot.window) || ++focus_attempts_>8)
                        throw std::runtime_error("Roblox did not become the active application before starting");
                    return;
                }
                start_timer_.stop(); focus_attempts_=0;
                if (pending_feature_) { auto launch=std::move(*pending_feature_); pending_feature_.reset(); session_.start_feature(snapshot.window,std::move(launch)); }
                else if (routine_) { if (resuming_) routine_->resume(); else routine_->start(snapshot.window); }
                else if (resuming_) session_.resume();
                else throw std::logic_error("No session work was prepared");
            } catch (const std::exception& e) { start_failed(q(e.what())); }
        });
        auto timer=new QTimer(this); timer->setInterval(150);
        connect(timer,&QTimer::timeout,this,[this,data,stop,start_macro,preview,now_title,status_setup,setup_step,player_speed,equipment,existing_hive,reconnect_hours,reconnect_minute] {
            const auto snapshot=session_.snapshot();
            const bool lookup_session=snapshot.feature && snapshot.feature->module_id==hive::app::remote_inventory_id;
            if (inventory_lookup_ && lookup_session && !start_timer_.isActive() && snapshot.feature->state!=hive::automation::State::running)
                finish_inventory_lookup(q(snapshot.feature->message));
            follow_window(snapshot);
            hive::extensions::SessionView view{snapshot.status,snapshot.now,snapshot.generation,snapshot.feature,snapshot.pause_requests,{},snapshot.session_id,snapshot.server,snapshot.reconnecting,snapshot.restoring_window};
            bool routine_failed=false;
            if (routine_ && !start_timer_.isActive()) {
                view=routine_->tick(); extensions_->render();
                const auto loop_state=routine_->state();
                if (loop_state==hive::extensions::RoutineState::failed || loop_state==hive::extensions::RoutineState::stopped) {
                    routine_failed=loop_state==hive::extensions::RoutineState::failed;
                    routine_.reset();
                }
            } else extensions_->update(view);
            if (const auto hive=hive_setup_->read(); hive && hive->claimed_slot
                && hive->context.window.id==snapshot.window.id && hive->context.generation==snapshot.generation
                && existing_hive->currentData().toUInt()!=*hive->claimed_slot) {
                const QSignalBlocker block(existing_hive);
                existing_hive->setCurrentIndex(existing_hive->findData(static_cast<int>(*hive->claimed_slot)));
                settings_.setValue("game/existingHive",static_cast<int>(*hive->claimed_slot));
            }
            const auto& status=view.status;
            if (status_page_->showing_activity())
                status_page_->upcoming(status.state==hive::RunState::running?extensions_->work_snapshot():hive::extensions::WorkSnapshot{},view.now,extensions_->run_order(),view.feature?view.feature->module_id:std::string{});
            QString activity="Other";
            if (view.feature && view.feature->state==hive::automation::State::running) switch (view.feature->activity) {
            case hive::WorkActivity::gathering: activity="Gathering"; break;
            case hive::WorkActivity::travelling: activity="Travelling"; break;
            case hive::WorkActivity::converting: activity="Converting"; break;
            case hive::WorkActivity::recovering: activity="Recovering"; break;
            case hive::WorkActivity::fighting: activity="Fighting"; break;
            case hive::WorkActivity::other: break;
            }
            if (!lookup_session && (discord_->settings().enabled || remote_->settings().enabled))
                report_observations_.request(snapshot,discord_->settings().buff_ids);
            const auto current_activity=view.feature?q(view.feature->activity_label):QString{};
            const auto reason=status.state!=hive::RunState::running && !status.reason.empty()?q(status.reason):
                view.feature && view.feature->state==hive::automation::State::failed?q(view.feature->message):q(status.reason);
            const auto failure=current_activity.isEmpty()?reason:current_activity+"\n"+reason;
            const auto state_key=QString::number(static_cast<int>(status.state));
            const bool state_changed=state_key!=last_status_;
            if (state_changed && status.state==hive::RunState::running && !lookup_session) {
                log("Macro started"); discord_->activity("Macro started");
            }
            // Runtime milestones happened before the terminal snapshot. Drain
            // them before publishing its outcome, including a startup failure.
            for (const auto& event:session_.take_activity_events()) {
                if (event.status.is_alert()) last_action_failure_=q(event.status.text());
                if (event.status.is_alert() && event.frame)
                    hive::app::save_failure_frame(QDir(data).filePath("last-action-failure.png"),event.frame,q(event.status.text()));
                const auto& reporting=discord_->settings();
                const bool photo=event.image_region.has_value() || (event.status.is_alert() && reporting.errors && reporting.error_screenshots);
                status_page_->event(event.status,reporting.enabled && photo?hive::app::game_image(event.frame,event.image_region):QImage{});
            }
            if (snapshot.feature && hive::automation::can_handoff(*snapshot.feature)) {
                const auto name=extensions_->feature_name(snapshot.feature->module_id);
                const bool skipped=snapshot.feature->state!=hive::automation::State::completed;
                const auto outcome=name+(snapshot.feature->state==hive::automation::State::failed?" attempt interrupted · ":
                    skipped?" deferred · ":" · ")+q(snapshot.feature->message);
                if (name!=q(snapshot.feature->module_id) && outcome!=last_outcome_) {
                    log(outcome);
                    if (snapshot.feature->state==hive::automation::State::failed && routine_)
                        discord_->activity_event({(name+" interrupted").toStdString(),snapshot.feature->message+"\nContinuing with other work.",hive::ActivityKind::recovery});
                    else if (snapshot.feature->state==hive::automation::State::failed) discord_->error(outcome);
                    else if (skipped) discord_->notice(outcome);
                    last_outcome_=outcome;
                }
            }
            // Publish the activity before starting its live counter message.
            if (status.state==hive::RunState::running && view.feature && view.feature->state==hive::automation::State::running) {
                last_outcome_.clear();
                if (!lookup_session) status_page_->activity(view.feature->status);
            }
            discord_->set_history_requested(remote_ && remote_->settings().enabled);
            if (!lookup_session) discord_->update(status.state,view.session_id,failure,activity,view.feature?q(view.feature->field):QString{});
            if (routine_failed || (!lookup_session && status.state!=hive::RunState::running && view.feature && view.feature->state==hive::automation::State::failed && !hive::automation::can_handoff(*view.feature))) {
                if (failure!=last_failure_) { discord_->error(failure); last_failure_=failure; last_action_failure_=failure; }
            } else last_failure_.clear();
            if (state_changed) {
                if (status.state!=hive::RunState::running && status.state!=hive::RunState::idle) {
                    const auto message=state_name(status.state)+(current_activity.isEmpty()?QString{}:" · "+current_activity)+(reason.isEmpty()?QString{}:" — "+reason);
                    log(message);
                    if (!lookup_session && last_failure_.isEmpty() && status.state!=hive::RunState::faulted) discord_->activity(message);
                }
                last_status_=state_key;
                if (status.state!=hive::RunState::running) { status_page_->clear_activity(); seen_observation_errors_.clear(); }
            }
            if (status.state==hive::RunState::running) {
                const auto reading=session_.observations();
                const auto error=q(reading.error);
                if (!error.isEmpty() && seen_observation_errors_.insert(error).second) log("Game reading: "+error);
                for (const auto& error:report_observations_.errors())
                    if (seen_observation_errors_.insert(error).second) log("Report reading: "+error);
            }
            auto state_text=state_name(status.state);
            auto action_text=QString(!status.reason.empty()?q(status.reason):status.job.empty()?"Enable your features, then start the macro.":q(status.job)+" · "+q(status.action));
            if (const auto& feature=view.feature) {
                const auto label=current_activity.isEmpty()?extensions_->feature_name(feature->module_id):current_activity;
                action_text=feature->state==hive::automation::State::running?label:
                    label+(feature->message.empty()?QString{}:"\n"+q(feature->message));
            }
            if (routine_ && status.state==hive::RunState::running && (!view.feature || hive::automation::can_handoff(view.feature->state))) action_text="Waiting for the next activity";
            if (routine_ && routine_->state()==hive::extensions::RoutineState::pausing) action_text="Will pause when the current activity finishes. Stop / Esc ends it immediately.";
            if (!launch_error_.isEmpty()) { state_text="Could not start"; action_text=launch_error_; }
            if (start_timer_.isActive()) {
                state_text=initial_join_ && countdown_==0?"Joining Bee Swarm":QString("Starting in %1…").arg(countdown_);
                action_text=initial_join_?q(initial_join_->status()):"Preparing Roblox.";
            }
            const bool active=status.state==hive::RunState::running || status.state==hive::RunState::paused;

            const bool can_start=!active && !start_timer_.isActive() && !updates_->installing();
            const auto step=can_start?setup_step():SetupStep::ready;
            if (can_start && launch_error_.isEmpty() && status.state==hive::RunState::idle) {
                switch (step) {
                case SetupStep::permissions:
                    state_text="Permissions needed"; action_text="Allow screen capture and input."; break;
                case SetupStep::move_speed:
                    state_text="Move speed needed"; action_text="Enter your move speed without temporary buffs."; break;
                case SetupStep::modules:
                    state_text="No modules enabled"; action_text="Choose what Aurex should run."; break;
                case SetupStep::ready:
                    state_text="Ready";
                    action_text=selected()?"Start macro runs your enabled modules.":"Bee Swarm will open on start.";
                    break;
                }
            }
            if (state_->text()!=state_text) state_->setText(state_text);
            if (action_->text()!=action_text) { action_->setText(action_text); preview->set_detail(action_text); }
            equipment->setEnabled(!active && !start_timer_.isActive());
            existing_hive->setEnabled(!active && !start_timer_.isActive());
            reconnect_hours->setEnabled(!active && !start_timer_.isActive());
            reconnect_minute->setEnabled(reconnect_hours->isEnabled() && reconnect_hours->currentData().toInt()>0);
            player_speed->set_available(!active && !start_timer_.isActive());
            const QString start_text=step==SetupStep::permissions?"Set permissions…":step==SetupStep::move_speed?"Set move speed…":
                step==SetupStep::modules?"Choose modules…":"Start macro";
            if (start_macro->text()!=start_text) start_macro->setText(start_text);
            const bool setup_needed=step!=SetupStep::ready;
            const QString activity_heading=setup_needed || !launch_error_.isEmpty() || status.state==hive::RunState::faulted?
                QString("Needs attention"):"Now · "+state_text;
            if (now_title->text()!=activity_heading) now_title->setText(activity_heading);
            if (setup_needed && status_setup->text()!=start_text) status_setup->setText(start_text);
            status_setup->setVisible(setup_needed);
            start_macro->setEnabled(can_start);
            pause_->setEnabled(active && !start_timer_.isActive()); stop->setEnabled(active || start_timer_.isActive());
            pause_->setToolTip(routine_?"Use F2 while Roblox is focused to pause after the current activity, cancel a pending pause, or resume. Esc stops immediately.":"Pause the current work.");
            const QString pause_text=status.state==hive::RunState::paused?"Resume":
                routine_?(routine_->state()==hive::extensions::RoutineState::pausing?"Cancel pause":"Pause after task"):"Pause";
            if (pause_->text()!=pause_text) pause_->setText(pause_text);
        }); timer->start();
        auto connection_timer=new QTimer(this); connection_timer->setInterval(2000);
        connect(connection_timer,&QTimer::timeout,this,[this] {
            const auto status=session_.status().state;
            if (status!=hive::RunState::running && status!=hive::RunState::paused && !start_timer_.isActive()) refresh();
        }); connection_timer->start(); refresh();
        hive::app::add_page_reveal(pages);
    }
    ~Window() override {
        start_timer_.stop();
        if (clips_) clips_->cancel();
        remote_.reset(); routine_.reset(); session_.stop();
    }
};
}
int main(int argc,char** argv) {
    if (argc==3 && std::strcmp(argv[1],"--apply-update")==0) {
#ifdef Q_OS_LINUX
        return 1;
#endif
        QCoreApplication helper(argc,argv);
        return hive::app::updates::apply_update(helper.arguments().at(2));
    }
    QApplication app(argc,argv);
    QCoreApplication::setApplicationVersion(AUREX_VERSION);
    app.setApplicationDisplayName("Aurex");
#ifndef Q_OS_MACOS
    app.setWindowIcon(QIcon(":/branding/aurex.png"));
#endif
    app.setApplicationName("Aurex"); app.setOrganizationName("Aurex");
    hive::apply_theme(app,hive::desktop_allows_motion());
    try {
        const auto directory=hive::app::prepare_local_data();
        const auto data_lock=hive::app::lock_local_data(directory);
        Window window(directory); window.show();
        const auto args=app.arguments();
        if (args.contains("--screenshot")) {
            const auto index=args.indexOf("--screenshot"); if (index+1>=args.size()) return 1;
            QTimer::singleShot(300,[&,path=args[index+1]] { app.exit(window.grab().save(path)?0:1); });
        }
        const auto cleanup=args.indexOf("--finish-update");
        if (cleanup>=0 && cleanup+1<args.size()) {
            auto timer=new QTimer(&window); timer->setInterval(1000);
            QObject::connect(timer,&QTimer::timeout,&window,[timer,path=args[cleanup+1],attempts=0]() mutable {
                if (hive::app::updates::cleanup_update(path) || ++attempts>=5) { timer->stop(); timer->deleteLater(); }
            }); timer->start();
        }
        const auto error=args.indexOf("--update-error");
        if (error>=0 && error+1<args.size()) QTimer::singleShot(0,&window,[&window,message=args[error+1]] {
            QMessageBox::warning(&window,"Aurex update",message);
        });
        return app.exec();
    } catch (const std::exception& error) {
        QMessageBox::critical(nullptr,"Aurex could not open",QString::fromUtf8(error.what()));
        return 1;
    }
}
