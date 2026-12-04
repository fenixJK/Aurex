#include "hive_view.hpp"
#include <algorithm>
#include <array>
#include <mutex>
#include <opencv2/imgproc.hpp>

namespace hive::game {
namespace {
std::optional<Rect> centered_honeycomb(const Frame& f) {
    // Sample only the search region into a small mask; no full-frame resize or DPI dependency.
    const double shrink=640./std::max(f.width,f.height);
    cv::Mat gold(std::max(1,static_cast<int>(std::lround(f.height*shrink))),
        std::max(1,static_cast<int>(std::lround(f.width*shrink))),CV_8U,cv::Scalar(0));
    const double scale_x=double(f.width)/gold.cols,scale_y=double(f.height)/gold.rows;
    const std::size_t stride=std::size_t(f.width)*4;
    // Keep the upper cell rows available when tools obscure the lower hive.
    for (int y=gold.rows*.10;y<gold.rows*.65;++y) {
        const double sy=(y+.5)*scale_y-.5,dy=sy-std::floor(sy);
        const auto* row=f.rgba.data()+static_cast<std::size_t>(sy)*stride;
        for (int x=gold.cols*.2;x<gold.cols*.8;++x) {
            const double sx=(x+.5)*scale_x-.5,dx=sx-std::floor(sx);
            const auto* pixel=row+static_cast<std::size_t>(sx)*4;
            const auto channel=[&](int c) { return static_cast<int>((1-dy)*((1-dx)*pixel[c]+dx*pixel[c+4])
                +dy*((1-dx)*pixel[stride+c]+dx*pixel[stride+c+4])+.5); };
            const int red=channel(0),green=channel(1),blue=channel(2);
            gold.at<std::uint8_t>(y,x)=channel(3)>=251 && red>=120 && green*100>=red*63
                && green*100<=red*105 && blue*100<=red*70 ? 255 : 0;
        }
    }
    // Bridge small lettering/highlight gaps in the cell rims before finding their interiors.
    cv::morphologyEx(gold,gold,cv::MORPH_CLOSE,cv::getStructuringElement(cv::MORPH_RECT,{5,5}));
    std::vector<std::vector<cv::Point>> contours;
    std::vector<cv::Vec4i> hierarchy;
    cv::findContours(gold,contours,hierarchy,cv::RETR_CCOMP,cv::CHAIN_APPROX_SIMPLE);
    std::vector<cv::Rect> cells;
    for (std::size_t i=0;i<contours.size();++i) {
        if (hierarchy[i][3]<0) continue;
        const auto box=cv::boundingRect(contours[i]);
        const double y=box.y+box.height*.5;
        if (box.width<8 || box.height<8 || box.width>140 || box.height>140
            || y>gold.rows*.5) continue;
        const double aspect=double(box.width)/box.height;
        // A frontal flat-top hexagon is wider than tall. A slightly clipped
        // supporting cell is usable only beside a clearly frontal neighbor;
        // square holes in bee faces and oblique hives still do not qualify.
        if (aspect<1.05 || aspect>1.6) continue;
        std::vector<cv::Point> hull;
        cv::convexHull(contours[i],hull);
        // Bees and lettering cut into cell interiors. Compare the enclosing
        // outline directly with a hexagon instead of counting its corners
        // or requiring an unobstructed interior.
        std::vector<cv::Point2f> normalized;
        for (const auto point : hull)
            normalized.push_back({float(point.x-box.x)/(box.width-1),float(point.y-box.y)/(box.height-1)});
        static const std::vector<cv::Point2f> hexagon{{0,.5},{.25,0},{.75,0},{1,.5},{.75,1},{.25,1}};
        std::vector<cv::Point2f> intersection;
        const double overlap=cv::intersectConvexConvex(normalized,hexagon,intersection);
        if (overlap/(cv::contourArea(normalized)+cv::contourArea(hexagon)-overlap)<.78) continue;
        cells.push_back(box);
    }
    // Match pairs from the same honeycomb, including a hidden intervening
    // cell. A central column or a balanced row establishes the screen's
    // heading without depending on which cells equipment happens to cover.
    for (std::size_t i=0;i<cells.size();++i) for (std::size_t j=i+1;j<cells.size();++j) {
        const auto& a=cells[i]; const auto& b=cells[j];
        if (a.width<a.height*1.1 && b.width<b.height*1.1) continue;
        // A clipped cell may be smaller, but unrelated gold effects should
        // not pair with a full-sized cell merely because they are nearby.
        if (std::min(a.width,b.width)*1.5<std::max(a.width,b.width)
            || std::min(a.height,b.height)*1.5<std::max(a.height,b.height)) continue;
        const double ax=a.x+a.width*.5,bx=b.x+b.width*.5;
        const double ay=a.y+a.height*.5,by=b.y+b.height*.5;
        const double dx=std::abs(ax-bx),dy=std::abs(ay-by);
        const double width=(a.width+b.width)*.5,height=(a.height+b.height)*.5;
        const auto central=[&](double x) { return x>=gold.cols*.44 && x<=gold.cols*.56; };
        const bool column=(central(ax) || central(bx))
            && dy>=std::min(a.height,b.height)*.5 && dy<=std::max(a.height,b.height)*4
            && dx<=std::max(a.width,b.width)*2.5;
        const bool row=std::min(ax,bx)<gold.cols*.44 && std::max(ax,bx)>gold.cols*.56
            && std::abs((ax+bx)*.5-gold.cols*.5)<=gold.cols*.035
            && dy<=height*.25 && dx>=width*2 && dx<=width*4.25;
        if (!column && !row) continue;
        const auto region=a|b;
        return Rect{double(region.x)/gold.cols,double(region.y)/gold.rows,
            double(region.width)/gold.cols,double(region.height)/gold.rows};
    }
    return {};
}
class HiveView final : public Detector {
public:
    std::shared_ptr<const Detection> detect(const DetectionInput& input) const override {
        const auto& f=input.frame;
        if (!f.valid() || !input.generation || (input.cancelled && input.cancelled())) return {};
        auto result=std::make_shared<HiveViewDetection>();
        result->region={Knowledge::unknown,{},f.captured,f.window,input.generation};
        const double scale=f.width/f.window.bounds.width,scale_y=f.height/f.window.bounds.height;
        if (scale<.5 || scale>4 || scale_y<.5 || scale_y>4 || std::abs(scale-scale_y)>.1
            || f.width>8192 || f.height>8192 || f.window.bounds.width<320 || f.window.bounds.height<200) return result;
        const auto region=centered_honeycomb(f);
        if (input.cancelled && input.cancelled()) return {};
        result->region={region?Knowledge::present:Knowledge::absent,region.value_or(Rect{}),f.captured,f.window,input.generation};
        return result;
    }
};
class SpawnDirection final : public Detector {
public:
    Rect capture_region() const override { return {.08,.16,.84,.26}; }
    std::shared_ptr<const Detection> detect(const DetectionInput& input) const override {
        const auto& f=input.frame;
        if (!f.valid() || !input.generation || (input.cancelled && input.cancelled())) return {};
        auto result=std::make_shared<Landmarks>();
        auto& direction=result->readings["spawn.direction"];
        direction={Knowledge::unknown,false,f.captured,f.window,input.generation};
        const auto region=capture_region();
        if (f.region.x>region.x || f.region.y>region.y || f.region.x+f.region.width<region.x+region.width
            || f.region.y+f.region.height<region.y+region.height) return result;
        // A new join supplies position, so only compare the hive backboards
        // with the outdoor scene. Sample two small side panels to avoid the
        // player's equipment, independently of resolution, DPI and lighting.
        std::array<double,2> gold_fraction{};
        unsigned outdoors=0,total=0;
        for (unsigned side=0;side<2;++side) {
            unsigned gold=0,samples=0;
            const double left=side?.64:.08;
            for (int row=0;row<24;++row) for (int col=0;col<64;++col) {
                const double x=left+(col+.5)*.28/64,y=.16+(row+.5)*.26/24;
                const int px=(x-f.region.x)*f.width/f.region.width,py=(y-f.region.y)*f.height/f.region.height;
                const auto* p=f.rgba.data()+(std::size_t(py)*f.width+px)*4;
                if (p[3]<251) continue;
                ++samples;
                gold+=p[0]>=35 && p[1]>=p[0]*.6 && p[1]<=p[0]*1.05 && p[2]<=p[0]*.7;
                const auto lo=std::min({p[0],p[1],p[2]}),hi=std::max({p[0],p[1],p[2]});
                outdoors+=(p[1]>=35 && p[1]>p[0]*1.2 && p[1]>p[2]*1.15)
                    || (lo>=75 && hi-lo<hi*.2);
            }
            total+=samples;
            gold_fraction[side]=samples?double(gold)/samples:0;
        }
        if (gold_fraction[0]>.4 && gold_fraction[1]>.4)
            direction={Knowledge::present,true,f.captured,f.window,input.generation};
        else if (total && gold_fraction[0]+gold_fraction[1]<.4 && outdoors>total*.35)
            direction={Knowledge::present,false,f.captured,f.window,input.generation};
        return result;
    }
};
class SpawnView final : public Detector {
public:
    std::shared_ptr<const Detection> detect(const DetectionInput& input) const override {
        const auto& f=input.frame;
        if (!f.valid() || !input.generation || (input.cancelled && input.cancelled())) return {};
        auto result=std::make_shared<Landmarks>();
        auto& reading=result->readings["spawn.reference"];
        reading={Knowledge::absent,false,f.captured,f.window,input.generation};
        // A hive-row view has several white platforms beneath honeycomb boards.
        // Normalize scene geometry by image size, independently of desktop DPI.
        const double dpi_x=f.width/f.window.bounds.width,dpi_y=f.height/f.window.bounds.height;
        if (dpi_x<.5 || dpi_x>4 || dpi_y<.5 || dpi_y>4 || std::abs(dpi_x-dpi_y)>.1
            || f.width>8192 || f.height>8192 || f.window.bounds.width<320 || f.window.bounds.height<200) {
            reading.knowledge=Knowledge::unknown; return result;
        }
        cv::Mat rgba(f.height,f.width,CV_8UC4,const_cast<std::uint8_t*>(f.rgba.data())),small;
        const double scale=640./std::max(f.width,f.height);
        cv::resize(rgba,small,{},scale,scale,cv::INTER_AREA);
        // Night lighting darkens the same pads and backboards. Keep the
        // geometric checks at each exposure instead of requiring day-white
        // pixels or trusting the darkness alone as a spawn heading.
        for (const double exposure:{1.,.7,.5}) {
            cv::Mat white(small.rows,small.cols,CV_8U,cv::Scalar(0));
            for (int y=small.rows*.2;y<small.rows*.6;++y) for (int x=0;x<small.cols;++x) {
                const auto p=small.at<cv::Vec4b>(y,x);
                if (p[3]>=251 && std::min({p[0],p[1],p[2]})>=185*exposure
                    && std::max({p[0],p[1],p[2]})-std::min({p[0],p[1],p[2]})<40*exposure) white.at<std::uint8_t>(y,x)=255;
            }
            cv::morphologyEx(white,white,cv::MORPH_CLOSE,cv::getStructuringElement(cv::MORPH_RECT,{9,3}));
            std::vector<std::vector<cv::Point>> contours;
            cv::findContours(white,contours,cv::RETR_EXTERNAL,cv::CHAIN_APPROX_SIMPLE);
            std::vector<std::pair<cv::Rect,bool>> platforms;
            for (const auto& contour:contours) {
                const auto box=cv::boundingRect(contour);
                if (box.width<small.cols*.04 || box.width>small.cols*.3 || box.height<3
                    || box.y+box.height>small.rows*.45
                    || box.width<box.height*2.5 || box.width>box.height*16 || cv::contourArea(contour)<box.area()*.4) continue;
                // Red claim arrows end on the white pads of unowned hives. They
                // distinguish unclaimed spawn from a close view of an owned hive.
                unsigned red=0;
                for (int y=box.y;y<box.y+box.height;++y) for (int x=box.x;x<box.x+box.width;++x) {
                    const auto p=small.at<cv::Vec4b>(y,x);
                    red+=p[0]>150*exposure && p[0]>p[1]*1.6 && p[0]>p[2]*1.6;
                }
                unsigned gold=0,total=0;
                for (int y=std::max(0,box.y-int(small.rows*.18));y<box.y;++y) for (int x=box.x;x<box.x+box.width;++x) {
                    const auto p=small.at<cv::Vec4b>(y,x); ++total;
                    gold+=p[0]>=80*exposure && p[1]>=p[0]*.6 && p[1]<=p[0]*1.05 && p[2]<=p[0]*.7;
                }
                if (gold*4<total) continue;
                // The red arrow must terminate below an empty golden backboard;
                // a red tool in front of a leaderboard is not a claim arrow.
                const bool available=red && gold>=total*.65;
                for (const auto& [other,other_red]:platforms) {
                    const double a=box.x+box.width*.5,b=other.x+other.width*.5;
                    if ((!available && !other_red) || std::min(a,b)>small.cols*.45 || std::max(a,b)<small.cols*.55
                        || std::abs(box.y-other.y)>small.rows*.06) continue;
                    reading.knowledge=Knowledge::present; reading.value=true;
                    return result;
                }
                platforms.emplace_back(box,available);
            }
            // A row of aligned gold-backed platforms also establishes the
            // heading when equipment hides the center pad or its claim arrow.
            for (const auto& [center,_]:platforms) {
                const auto aligned=[&](const cv::Rect& other) {
                    return std::abs(center.y-other.y)<=std::max(center.height,other.height)
                        && std::min(center.width,other.width)*2>=std::max(center.width,other.width);
                };
                const auto left=std::find_if(platforms.begin(),platforms.end(),[&](const auto& platform) {
                    const auto& box=platform.first;
                    return box.br().x<center.x && box.br().x<small.cols*.45 && aligned(box);
                });
                const auto right=std::find_if(platforms.begin(),platforms.end(),[&](const auto& platform) {
                    const auto& box=platform.first;
                    return box.x>center.br().x && box.x>small.cols*.55 && aligned(box);
                });
                if (left!=platforms.end() && right!=platforms.end()) {
                    reading.knowledge=Knowledge::present; reading.value=true;
                    return result;
                }
            }
        }
        return result;
    }
};
class HiveReference final : public LandmarkSource {
    std::shared_ptr<const DetectionSource> pixels_;
    mutable std::mutex mutex_;
    mutable ObservationContext context_;
    mutable Time processed_{Time(-1)};
public:
    explicit HiveReference(std::shared_ptr<const DetectionSource> pixels):pixels_(std::move(pixels)) {}
    Observation<bool> read(const ObservationContext& c) const override {
        std::lock_guard lock(mutex_);
        if (c.generation!=context_.generation || c.window.id!=context_.window.id || c.window.process!=context_.window.process
            || c.window.bounds!=context_.window.bounds) processed_=Time(-1);
        context_=c;
        // This source reports camera geometry. The hive workflow owns the
        // proximity prerequisite; a second prompt read must not hide frames.
        const auto packet=pixels_->read();
        if (!packet || !packet->error.empty()) return {};
        const auto& context=packet->context;
        const Observation<bool> envelope{Knowledge::present,true,context.now,context.window,context.generation};
        if (!envelope.has_value(c,Time(2000))) return {};
        const auto* detected=dynamic_cast<const HiveViewDetection*>(packet->value.get());
        if (!detected) return {};
        const auto& region=detected->region;
        if (!region.usable(c,Time(2000)) || region.captured!=context.now || context.now<processed_) return {};
        processed_=context.now;
        if (region.knowledge==Knowledge::absent) return {Knowledge::absent,false,region.captured,c.window,c.generation};
        if (!region.value.valid()
            || region.value.x<0 || region.value.y<0 || region.value.x+region.value.width>1.000001
            || region.value.y+region.value.height>1.000001) return {};
        return {Knowledge::present,true,region.captured,c.window,c.generation};
    }
};
}
std::shared_ptr<const Detector> hive_view_detector() { return std::make_shared<HiveView>(); }
std::shared_ptr<const Detector> spawn_direction_detector() { return std::make_shared<SpawnDirection>(); }
std::shared_ptr<const Detector> spawn_view_detector() { return std::make_shared<SpawnView>(); }
std::shared_ptr<const LandmarkSource> hive_reference_source(std::shared_ptr<const DetectionSource> pixels) {
    if (!pixels) throw std::invalid_argument("Hive reference requires pixel observations");
    return std::make_shared<HiveReference>(std::move(pixels));
}
}
