#include "platform.hpp"
#include "ocr.hpp"
#include <QCoreApplication>
#include <QDesktopServices>
#include <QUrl>
#include <tesseract/baseapi.h>
#include <allheaders.h>
#include <X11/keysym.h>
#include <xcb/xcb.h>
#include <xcb/xcb_keysyms.h>
#include <xcb/xtest.h>
#include <array>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string_view>

namespace hive {
namespace {
template<class T> using Reply=std::unique_ptr<T,decltype(&std::free)>;
template<class T> Reply<T> reply(T* value) { return {value,std::free}; }

constexpr std::array<unsigned,static_cast<unsigned>(Key::chat_submit)+1> symbols{
    XK_w,XK_s,XK_a,XK_d,XK_space,XK_e,XK_comma,XK_period,0,
    XK_1,XK_2,XK_3,XK_4,XK_5,XK_6,XK_7,XK_Page_Up,XK_Page_Down,XK_i,XK_o,
    XK_Shift_L,XK_0,XK_8,XK_9,XK_a,XK_Escape,XK_r,XK_Return,XK_slash,XK_Return
};
std::string lower(std::string value) {
    for (auto& c:value) c=static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return value;
}
bool wayland_session() {
    const auto* type=std::getenv("XDG_SESSION_TYPE");
    const auto* display=std::getenv("WAYLAND_DISPLAY");
    return (type && std::string_view(type)=="wayland") || (display && *display);
}
class LinuxDesktop final : public Desktop {
    std::unique_ptr<xcb_connection_t,decltype(&xcb_disconnect)> connection_{nullptr,xcb_disconnect};
    std::unique_ptr<xcb_key_symbols_t,decltype(&xcb_key_symbols_free)> keys_{nullptr,xcb_key_symbols_free};
    std::mutex mutex_;
    xcb_window_t root_{},target_{};
    xcb_atom_t clients_{},active_{},name_{},utf8_{},close_{};
    xcb_keycode_t escape_{},pause_{};
    std::array<xcb_keycode_t,symbols.size()> pressed_{};
    bool xtest_{},primary_{};
    xcb_connection_t* display() const { return connection_.get(); }
    bool connected() const { return display() && !xcb_connection_has_error(display()); }
    bool can_input() const { return connected() && xtest_ && keys_ && escape_ && pause_; }
    xcb_atom_t atom(std::string_view name) {
        auto result=reply(xcb_intern_atom_reply(display(),xcb_intern_atom(display(),false,name.size(),name.data()),nullptr));
        return result?result->atom:0;
    }
    Reply<xcb_get_property_reply_t> property(xcb_window_t window,xcb_atom_t name,xcb_atom_t type,unsigned length) {
        return reply(xcb_get_property_reply(display(),xcb_get_property(display(),false,window,name,type,0,length),nullptr));
    }
    std::uint32_t number(xcb_window_t window,xcb_atom_t name,xcb_atom_t type) {
        const auto value=property(window,name,type,1);
        std::uint32_t result{};
        if (value && value->type==type && value->format==32 && value->value_len)
            std::memcpy(&result,xcb_get_property_value(value.get()),sizeof(result));
        return result;
    }
    std::string string(xcb_window_t window,xcb_atom_t name,xcb_atom_t type) {
        const auto value=property(window,name,type,256);
        if (!value || value->type!=type || value->format!=8) return {};
        return {static_cast<const char*>(xcb_get_property_value(value.get())),value->value_len};
    }
    Window describe(xcb_window_t window) {
        if (!window || window==root_) return {};
        const auto names=lower(string(window,XCB_ATOM_WM_CLASS,XCB_ATOM_STRING));
        bool sober=false;
        for (std::size_t begin=0;begin<names.size();) {
            const auto end=names.find('\0',begin);
            const auto item=std::string_view(names).substr(begin,end-begin);
            if (item=="sober" || item=="org.vinegarhq.sober") { sober=true; break; }
            if (end==std::string::npos) break;
            begin=end+1;
        }
        if (!sober) return {};
        auto attributes=reply(xcb_get_window_attributes_reply(display(),xcb_get_window_attributes(display(),window),nullptr));
        if (!attributes || attributes->map_state!=XCB_MAP_STATE_VIEWABLE || attributes->override_redirect) return {};
        auto geometry=reply(xcb_get_geometry_reply(display(),xcb_get_geometry(display(),window),nullptr));
        if (!geometry || geometry->width<300 || geometry->height<200) return {};
        auto origin=reply(xcb_translate_coordinates_reply(display(),xcb_translate_coordinates(display(),window,root_,0,0),nullptr));
        if (!origin || !origin->same_screen) return {};
        auto title=string(window,name_,utf8_);
        if (title.empty()) title=string(window,XCB_ATOM_WM_NAME,XCB_ATOM_STRING);
        if (lower(title)=="sober settings") return {};
        // Sober's sandbox can report the same _NET_WM_PID after a restart.
        // The X11 client window ID distinguishes the old and new instances.
        return {window,window,std::move(title),{double(origin->dst_x),double(origin->dst_y),double(geometry->width),double(geometry->height)}};
    }
    bool focused(xcb_window_t window) {
        if (!window) return false;
        const auto active=number(root_,active_,XCB_ATOM_WINDOW);
        if (active && active!=window) return false;
        const auto focus=reply(xcb_get_input_focus_reply(display(),xcb_get_input_focus(display()),nullptr));
        return focus && focus->focus==window;
    }
    bool message(xcb_window_t window,xcb_atom_t type,std::array<std::uint32_t,5> data) {
        xcb_client_message_event_t event{};
        event.response_type=XCB_CLIENT_MESSAGE; event.format=32; event.window=window; event.type=type;
        std::copy(data.begin(),data.end(),event.data.data32);
        const auto error=reply(xcb_request_check(display(),xcb_send_event_checked(display(),false,root_,
            XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY|XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT,reinterpret_cast<const char*>(&event))));
        return !error && connected();
    }
    xcb_keycode_t keycode(unsigned symbol) const {
        auto values=reply(xcb_key_symbols_get_keycode(keys_.get(),symbol));
        return values?values.get()[0]:0;
    }
    void require_target() {
        if (!can_input() || !focused(target_)) throw std::runtime_error("Keep Sober in the foreground for input");
    }
    void input(std::uint8_t type,std::uint8_t detail,int x=0,int y=0) {
        const auto error=reply(xcb_request_check(display(),xcb_test_fake_input_checked(display(),type,detail,XCB_CURRENT_TIME,root_,x,y,0)));
        if (error || !connected()) throw std::runtime_error("X11 could not send input");
    }
public:
    LinuxDesktop() {
        if (wayland_session()) return;
        int index=0;
        connection_.reset(xcb_connect(nullptr,&index));
        if (!connected()) return;
        auto screens=xcb_setup_roots_iterator(xcb_get_setup(display()));
        while (index-->0 && screens.rem) xcb_screen_next(&screens);
        if (!screens.rem) { connection_.reset(); return; }
        root_=screens.data->root;
        clients_=atom("_NET_CLIENT_LIST"); active_=atom("_NET_ACTIVE_WINDOW");
        name_=atom("_NET_WM_NAME"); utf8_=atom("UTF8_STRING"); close_=atom("_NET_CLOSE_WINDOW");
        const auto extension=xcb_get_extension_data(display(),&xcb_test_id);
        xtest_=extension && extension->present;
        keys_.reset(xcb_key_symbols_alloc(display()));
        if (keys_) { escape_=keycode(XK_Escape); pause_=keycode(XK_F2); }
    }
    Permissions permissions() override {
        std::lock_guard lock(mutex_);
        if (!connected()) return {false,false,"Sign in to an X11 session to use Aurex with Sober."};
        if (!can_input()) return {true,false,"The X11 server must provide XTEST keyboard and mouse control."};
        return {true,true,"Open Sober in desktop mode and keep its window visible."};
    }
    void request_capture_permission() override {}
    void request_input_permission() override {}
    std::vector<Window> windows() override {
        std::lock_guard lock(mutex_);
        std::vector<Window> result;
        if (!connected()) return result;
        const auto list=property(root_,clients_,XCB_ATOM_WINDOW,4096);
        if (list && list->type==XCB_ATOM_WINDOW && list->format==32) {
            const auto ids=static_cast<const xcb_window_t*>(xcb_get_property_value(list.get()));
            for (unsigned i=0;i<list->value_len;++i)
                if (auto item=describe(ids[i]);item.id) result.push_back(std::move(item));
        }
        return result;
    }
    Snapshot inspect(std::uint64_t id) override {
        std::lock_guard lock(mutex_);
        if (!connected() || id>std::numeric_limits<xcb_window_t>::max()) return {};
        auto window=describe(id);
        const bool active=window.id && focused(id);
        if (active) target_=id;
        const auto state=reply(xcb_query_keymap_reply(display(),xcb_query_keymap(display()),nullptr));
        const auto down=[&](auto code) { return code && state && (state->keys[code/8] & (1U<<(code%8))); };
        return {std::move(window),active,can_input(),down(escape_) && !pressed_[unsigned(Key::game_menu)],down(pause_)};
    }
    bool focus_client(const Window& window) override {
        std::lock_guard lock(mutex_);
        if (!connected() || !window.id || window.id>std::numeric_limits<xcb_window_t>::max()) return false;
        const auto current=describe(window.id);
        return current.id && current.process==window.process &&
            (focused(window.id) || message(window.id,active_,{1,XCB_CURRENT_TIME,0,0,0}));
    }
    bool client_lifecycle_available() const override { return true; }
    bool client_running(std::int64_t pid) override {
        const auto clients=windows();
        return std::any_of(clients.begin(),clients.end(),[&](const auto& window) { return window.process==pid; });
    }
    bool close_client(const Window& window) override {
        std::lock_guard lock(mutex_);
        if (!connected() || !window.id || window.id>std::numeric_limits<xcb_window_t>::max()) return false;
        const auto current=describe(window.id);
        return current.id && current.process==window.process && message(window.id,close_,{XCB_CURRENT_TIME,1,0,0,0});
    }
    std::future<bool> open_client(const std::string& uri) override {
        auto result=std::make_shared<std::promise<bool>>();
        auto pending=result->get_future();
        const auto url=QUrl(QString::fromStdString(uri),QUrl::StrictMode);
        auto* app=QCoreApplication::instance();
        if (!app || !url.isValid() || (url.scheme()!="roblox" && url.scheme()!="roblox-player") ||
            !QMetaObject::invokeMethod(app,[url,result] { result->set_value(QDesktopServices::openUrl(url)); },Qt::QueuedConnection))
            result->set_value(false);
        return pending;
    }
    Frame capture(std::uint64_t id) override { return capture(id,{0,0,1,1}); }
    Frame capture(std::uint64_t id,Rect region) override {
        std::lock_guard lock(mutex_);
        auto window=connected() && id<=std::numeric_limits<xcb_window_t>::max()?describe(id):Window{};
        if (!window.id || !focused(id)) throw std::runtime_error("Keep Sober visible and in the foreground for capture");
        if (!region.valid() || region.x<0 || region.y<0 || region.x+region.width>1 || region.y+region.height>1)
            throw std::invalid_argument("Invalid capture region");
        const auto width=window.bounds.width,height=window.bounds.height;
        const int left=std::floor(region.x*width),top=std::floor(region.y*height);
        const int w=std::ceil((region.x+region.width)*width)-left,h=std::ceil((region.y+region.height)*height)-top;
        if (left>32767 || top>32767 || w>16384 || h>16384) throw std::runtime_error("Sober window is too large for capture");
        auto image=reply(xcb_get_image_reply(display(),xcb_get_image(display(),XCB_IMAGE_FORMAT_Z_PIXMAP,id,left,top,w,h,~0U),nullptr));
        if (!image || !focused(id) || describe(id).bounds!=window.bounds) throw std::runtime_error("Sober window changed during capture");
        const auto setup=xcb_get_setup(display());
        auto format=xcb_setup_pixmap_formats_iterator(setup);
        while (format.rem && format.data->depth!=image->depth) xcb_format_next(&format);
        if (!format.rem || format.data->bits_per_pixel!=32 || format.data->scanline_pad!=32 ||
            setup->image_byte_order!=XCB_IMAGE_ORDER_LSB_FIRST || xcb_get_image_data_length(image.get())!=w*h*4)
            throw std::runtime_error("Use a standard 24-bit or 32-bit X11 display for capture");
        const auto* bytes=xcb_get_image_data(image.get());
        Frame frame{window,monotonic_now(),w,h,{bytes,bytes+std::size_t(w)*h*4}};
        frame.region={left/width,top/height,w/width,h/height};
        for (std::size_t i=0;i<frame.rgba.size();i+=4) {
            std::swap(frame.rgba[i],frame.rgba[i+2]); frame.rgba[i+3]=255;
        }
        return frame;
    }
    std::vector<TextLine> recognize(const Frame& frame) override { return recognize(frame,{}); }
    std::vector<TextLine> recognize(const Frame& frame,const std::function<bool()>& cancelled) override {
        if (!frame.valid()) throw std::invalid_argument("Invalid OCR frame");
        thread_local auto api=[] {
            auto reader=std::make_unique<tesseract::TessBaseAPI>();
            if (reader->Init(nullptr,"eng")) throw std::runtime_error("Install the English Tesseract language data");
            return reader;
        }();
        return recognize_tiled({frame.width,frame.height,frame.rgba},2048,[&](const OcrImage& image) {
            api->SetPageSegMode(tesseract::PSM_SPARSE_TEXT);
            api->SetImage(image.rgba.data(),image.width,image.height,4,image.width*4);
            const int scale=image.width*image.height<=320000?2:1;
            if (scale==2) {
                // Preserve thin strokes by enlarging the input before thresholding.
                auto* source=api->GetInputImage();
                auto* scaled=source?pixScale(source,2,2):nullptr;
                if (!scaled) throw std::runtime_error("Could not enlarge small game text");
                api->SetImage(scaled); pixDestroy(&scaled);
            }
            if (api->Recognize(nullptr)) throw std::runtime_error("Tesseract could not read the game frame");
            std::vector<TextLine> lines;
            std::unique_ptr<tesseract::ResultIterator> it(api->GetIterator());
            if (it) do {
                constexpr auto line=tesseract::RIL_TEXTLINE;
                std::unique_ptr<char[]> text(it->GetUTF8Text(line));
                int x=0,y=0,right=0,bottom=0;
                if (!text || !it->BoundingBox(line,&x,&y,&right,&bottom)) continue;
                std::string value(text.get());
                while (!value.empty() && std::isspace(static_cast<unsigned char>(value.back()))) value.pop_back();
                lines.push_back({std::move(value),{double(x)/scale,double(y)/scale,double(right-x)/scale,double(bottom-y)/scale},std::clamp(it->Confidence(line)/100.f,0.f,1.f)});
            } while (it->Next(tesseract::RIL_TEXTLINE));
            return lines;
        },cancelled);
    }
    void key(Key key,bool down) override {
        std::lock_guard lock(mutex_);
        if (down) require_target();
        if (key==Key::primary) {
            if (down==primary_) return;
            input(down?XCB_BUTTON_PRESS:XCB_BUTTON_RELEASE,1); primary_=down;
            return;
        }
        const auto index=static_cast<unsigned>(key);
        if (index>=pressed_.size()) throw std::invalid_argument("Unsupported keyboard key");
        auto& held=pressed_[index];
        if (bool(held)==down) return;
        const auto code=down?keycode(symbols[index]):held;
        if (!code) throw std::runtime_error("Required key is missing from the X11 keyboard layout");
        const auto modifier=key==Key::select_all?keycode(XK_Control_L):0;
        if (key==Key::select_all && !modifier) throw std::runtime_error("Control key is missing from the X11 keyboard layout");
        if (down && modifier) input(XCB_KEY_PRESS,modifier);
        try { input(down?XCB_KEY_PRESS:XCB_KEY_RELEASE,code); held=down?code:0; }
        catch (...) { if (modifier) input(XCB_KEY_RELEASE,modifier); throw; }
        if (!down && modifier) input(XCB_KEY_RELEASE,modifier);
    }
    void pointer(Point point) override {
        std::lock_guard lock(mutex_); require_target();
        if (!std::isfinite(point.x) || !std::isfinite(point.y) || point.x<0 || point.y<0 || point.x>32767 || point.y>32767)
            throw std::invalid_argument("Pointer is outside the X11 display");
        input(XCB_MOTION_NOTIFY,0,std::lround(point.x),std::lround(point.y));
    }
    void scroll(int lines) override {
        std::lock_guard lock(mutex_); require_target();
        const auto button=lines>0?4:5;
        for (int i=0;i<std::abs(std::clamp(lines,-40,40));++i) {
            input(XCB_BUTTON_PRESS,button); input(XCB_BUTTON_RELEASE,button);
        }
    }
};
}
std::unique_ptr<Desktop> make_desktop() { return std::make_unique<LinuxDesktop>(); }
bool desktop_allows_motion() { return true; }
}
