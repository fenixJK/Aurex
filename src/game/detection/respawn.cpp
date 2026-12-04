#include "respawn.hpp"
#include "visual_labels.hpp"
#include "landmarks.hpp"
#include "perception.hpp"
#include "connection.hpp"
#include "conversation.hpp"
#include <algorithm>
#include <array>
#include <opencv2/imgproc.hpp>

namespace hive::game {
namespace {
bool compact_respawn_controls(const Frame& frame) {
    // The compact sidebar stacks Leave above Respawn. The shortcut boxes
    // stay legible at viewport sizes where the captions are only a few pixels tall.
    const int top=int(frame.height*.82),width=int(frame.width*.22);
    if (width<20 || frame.height-top<20) return false;
    const cv::Mat pixels(frame.height,frame.width,CV_8UC4,const_cast<std::uint8_t*>(frame.rgba.data()));
    const auto sidebar=pixels(cv::Rect(0,top,width,frame.height-top));
    cv::Mat ink;
    cv::cvtColor(sidebar,ink,cv::COLOR_RGBA2GRAY);
    cv::threshold(ink,ink,90,255,cv::THRESH_BINARY);
    std::vector<std::vector<cv::Point>> contours;
    std::vector<cv::Vec4i> hierarchy;
    cv::findContours(ink,contours,hierarchy,cv::RETR_CCOMP,cv::CHAIN_APPROX_SIMPLE);
    std::vector<cv::Rect> shortcuts;
    for (std::size_t i=0;i<contours.size();++i) {
        if (hierarchy[i][3]>=0 || hierarchy[i][2]<0) continue;
        const auto box=cv::boundingRect(contours[i]);
        if (box.height<6 || box.height>ink.rows/3 || std::abs(box.width-box.height)>box.height*.25) continue;
        const auto hole=cv::boundingRect(contours[hierarchy[i][2]]);
        if (hole.area()>=box.area()*.4) shortcuts.push_back(box);
    }
    for (const auto& leave:shortcuts) {
        const int h=leave.height;
        const int y=leave.y+h/2,left=leave.x-h*2,right=leave.x+leave.width+h*3;
        if (left<0 || right>=sidebar.cols) continue;
        // The primary Leave button extends well past its outlined shortcut.
        const auto blue=[&](int x) {
            const auto p=sidebar.at<cv::Vec4b>(y,x);
            return p[2]-p[0]>=24 && p[2]-p[1]>=16;
        };
        if (!blue(left) || !blue(right)) continue;
        for (const auto& respawn:shortcuts) {
            const int gap=respawn.y-leave.y;
            if (gap>=h*1.4 && gap<=h*2.6 && std::abs(leave.x-respawn.x)<=h*.8
                && std::abs(h-respawn.height)<=h*.25 && ink.rows-respawn.br().y<=h*2)
                return true;
        }
    }
    return false;
}
}
Observation<bool> read_empty_health_bar(const Frame& frame,std::uint64_t generation) {
    Observation<bool> result{Knowledge::unknown,false,frame.captured,frame.window,generation};
    if (!frame.valid() || !frame.window.bounds.valid() || !generation || frame.window.bounds.width<300) return result;
    const double scale=frame.width/frame.window.bounds.width;
    if (scale<.5 || scale>4 || frame.height<80*scale) return result;
    auto color=[&](double from_right,double y) {
        const int x=frame.width-1-int(std::round(from_right*scale)),row=int(std::round(y*scale));
        const auto index=(std::size_t(row)*frame.width+x)*4;
        return std::array<int,4>{frame.rgba[index],frame.rgba[index+1],frame.rgba[index+2],frame.rgba[index+3]};
    };
    result.knowledge=Knowledge::present;
    for (int y=30;y<=66;++y) for (int offset=-3;offset<=3;++offset) {
        const auto fill=color(76+offset,y);
        const auto [lo,hi]=std::minmax({fill[0],fill[1],fill[2]});
        if (fill[3]<250 || lo<40 || hi>180 || hi-lo>65) continue;
        auto same=[&](const auto& c) {
            return c[3]>=250 && std::abs(c[0]-fill[0])<=12 && std::abs(c[1]-fill[1])<=12 && std::abs(c[2]-fill[2])<=12;
        };
        auto border=[&](const auto& c) {
            return c[3]>=250 && c[0]+c[1]+c[2]+36<fill[0]+fill[1]+fill[2];
        };
        bool empty=true;
        for (int x:{25,45,76,105,132}) {
            if (!same(color(x+offset,y)) || !same(color(x+offset,y-3)) || !same(color(x+offset,y+3))
                || !border(color(x+offset,y-8)) || !border(color(x+offset,y+8))) { empty=false; break; }
        }
        if (empty && border(color(139+offset,y)) && border(color(17+offset,y))) {
            result.value=true; return result;
        }
    }
    return result;
}
Observation<RespawnView> read_respawn_menu(const Frame& f,std::uint64_t generation) {
    Observation<RespawnView> result{Knowledge::unknown,{},f.captured,f.window,generation};
    if (!f.valid() || !f.window.id || !generation) return result;
    // The HUD can remain readable behind Roblox's translucent menu.
    // Resolve its controls before accepting the underlying game view.
    static constexpr std::array<std::string_view,7> controls{"Reset","Respawn","Cancel","Don't Respawn","Reset Character","Resume","Leave"};
    const auto labels=fixed_ui_labels(f,{0,.2,1,.8},controls);
    std::vector<const TextLine*> resets,cancels,leaves,resumes;
    for (const auto& label:labels) {
        auto& targets=label.text=="Cancel" || label.text=="Don't Respawn"?cancels:
            label.text=="Leave"?leaves:label.text=="Resume"?resumes:resets;
        targets.push_back(&label);
    }
    auto aligned=[](const Rect& a,const Rect& b) {
        return std::abs(a.y+a.height/2-b.y-b.height/2)<std::max(a.height,b.height)*.6;
    };
    // A label elsewhere in the game or chat is not another menu. Resolve
    // complete control groups before deciding that a view is ambiguous.
    std::optional<Rect> confirmation;
    for (const auto* reset:resets) for (const auto* cancel:cancels) {
        const auto a=reset->pixels,b=cancel->pixels;
        if (aligned(a,b) && std::abs(a.x-b.x)>std::max(a.width,b.width)) {
            if (confirmation && *confirmation!=a) return result;
            confirmation=a;
        }
    }
    if (confirmation) {
        const auto a=*confirmation;
        result.knowledge=Knowledge::present;
        result.value={RespawnScreen::confirmation,Point{(a.x+a.width/2)/f.width,(a.y+a.height/2)/f.height}};
        return result;
    }
    for (const auto* reset:resets) for (const auto* leave:leaves) {
        const auto a=reset->pixels,b=leave->pixels;
        const double height=std::max(a.height,b.height);
        const bool horizontal=aligned(a,b) && b.x<a.x
            && (std::none_of(resumes.begin(),resumes.end(),[&](const auto* resume) { return aligned(a,resume->pixels); })
                || std::any_of(resumes.begin(),resumes.end(),[&](const auto* resume) {
                return aligned(a,resume->pixels) && a.x<resume->pixels.x;
            }));
        // Roblox also places these shortcuts in a vertical sidebar.
        const bool vertical=std::abs(a.x-b.x)<=height*1.5 && a.x+a.width<f.width*.5
            && b.y-a.y>=height && b.y-a.y<=height*6;
        if (a.y>f.height*.6 && (horizontal || vertical)) {
            result.knowledge=Knowledge::present;
            result.value={RespawnScreen::menu,{}};
            return result;
        }
    }
    if (compact_respawn_controls(f)) {
        result.knowledge=Knowledge::present;
        result.value={RespawnScreen::menu,{}};
        return result;
    }
    result.knowledge=Knowledge::absent;
    return result;
}
namespace {
struct Packet final : Detection { Observation<RespawnView> view; };
bool visible_game(const DetectionInput& input) {
    if (!game_hud_visible(input.frame,input.generation) && !interaction_prompt_region(input.frame)) return false;
    // Gray scenery is only a candidate panel. Use the same verified dialog
    // evidence as connection recovery before rejecting a loaded game.
    const auto connection=read_connection_view(input.frame,input.generation,true).connection;
    return connection.knowledge==Knowledge::present && connection.value==Connection::connected;
}
class RespawnDetector final : public Detector {
    std::shared_ptr<const Detector> conversation_{conversation_detector()};
public:
    std::shared_ptr<const Detection> detect(const DetectionInput& input) const override {
        const auto& f=input.frame;
        if (!f.valid() || !f.window.id || !input.generation || (input.cancelled && input.cancelled())) return {};
        auto packet=std::make_shared<Packet>();
        packet->view={Knowledge::unknown,{},f.captured,f.window,input.generation};
        const auto health=read_empty_health_bar(f,input.generation);
        const auto menu=read_respawn_menu(f,input.generation);
        if (menu.knowledge!=Knowledge::absent) { packet->view=menu; return packet; }
        // NPC dialogue can keep its camera after the character respawns.
        // A visible HUD behind it does not mean control returned to the player.
        const auto talk=std::dynamic_pointer_cast<const ConversationDetection>(conversation_->detect(input));
        if (talk && talk->view.visible) {
            packet->view.knowledge=Knowledge::present;
            packet->view.value={RespawnScreen::conversation,talk->view.next};
            return packet;
        }
        if (visible_game(input)) {
            packet->view.knowledge=Knowledge::present;
            packet->view.value={health.value?RespawnScreen::respawning:RespawnScreen::game,{}};
        } else if (health.knowledge==Knowledge::present && health.value) {
            packet->view.knowledge=Knowledge::present;
            packet->view.value={RespawnScreen::respawning,{}};
        }
        return packet;
    }
};
class ObservedRespawn final : public RespawnSource {
    std::shared_ptr<const DetectionSource> source_;
public:
    explicit ObservedRespawn(std::shared_ptr<const DetectionSource> source):source_(std::move(source)) {}
    Observation<RespawnView> read(const ObservationContext& context) const override {
        const auto reading=source_->read();
        if (!reading) return {};
        const auto& stamp=reading->context;
        const Observation<bool> captured{Knowledge::present,true,stamp.now,stamp.window,stamp.generation};
        if (!captured.has_value(context,respawn_menu_response_time)) return {};
        if (!reading->error.empty())
            return {Knowledge::unknown,{RespawnScreen::game,{},reading->error},stamp.now,stamp.window,stamp.generation};
        const auto packet=std::dynamic_pointer_cast<const Packet>(reading->value);
        if (!packet || packet->view.captured!=reading->context.now
            || packet->view.window.id!=reading->context.window.id || packet->view.window.process!=reading->context.window.process
            || packet->view.window.bounds!=reading->context.window.bounds || packet->view.generation!=reading->context.generation) return {};
        // Retain provenance through the response deadline, including unknown
        // or delayed frames. The workflow separately enforces the shorter live
        // game freshness budget and requires every control to follow its key.
        return packet->view;
    }
};
}
std::shared_ptr<const Detector> respawn_detector() { return std::make_shared<RespawnDetector>(); }
std::shared_ptr<const RespawnSource> respawn_source(std::shared_ptr<const DetectionSource> source) {
    if (!source) throw std::invalid_argument("Respawn observations need a detection source");
    return std::make_shared<ObservedRespawn>(std::move(source));
}
}
