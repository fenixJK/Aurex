#include "landmarks.hpp"
#include "perception.hpp"
#include "prompt_labels.hpp"
#include "mask_match.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <opencv2/imgproc.hpp>
#include <span>
#include <stdexcept>
#include <vector>

namespace hive::game {
namespace {
using detail::reference;
using detail::similarity;
cv::Rect first_line(const cv::Mat& ink,double minimum) {
    for (int row=0;row<ink.rows;) {
        if (!cv::countNonZero(ink.row(row))) { ++row; continue; }
        const int top=row++;
        while (row<ink.rows && cv::countNonZero(ink.row(row))) ++row;
        // Exclude a HUD border clipped into the caption crop at any UI scale.
        if (row-top<minimum) continue;
        return cv::boundingRect(ink.rowRange(top,row))+cv::Point(0,top);
    }
    return {};
}
std::vector<cv::Rect> word_boxes(const cv::Mat& line,double gap=.25) {
    std::vector<cv::Rect> words;
    for (int x=0;x<line.cols;) {
        if (!cv::countNonZero(line.col(x))) { ++x; continue; }
        const int left=x++;
        int right=x;
        while (x<line.cols && x-right<line.rows*gap) {
            if (cv::countNonZero(line.col(x))) right=x+1;
            ++x;
        }
        words.push_back(cv::boundingRect(line.colRange(left,right))+cv::Point(left,0));
    }
    return words;
}
float words_similarity(const cv::Mat& line,const cv::Mat& pattern,unsigned prefix) {
    const auto expected=word_boxes(pattern,.4);
    if (expected.size()<=prefix) return 0;
    float best=0;
    // Rasterization changes the apparent gaps between letters at small UI scales.
    for (double gap:{.25,.4}) {
        const auto words=word_boxes(line,gap);
        if (words.size()!=expected.size()) continue;
        float total=0;
        for (std::size_t i=0;i<expected.size();++i) {
            const auto score=similarity(line(words[i]),pattern(expected[i]));
            if (score<(i<prefix?.6f:.75f)) { total=0; break; }
            if (i>=prefix) total+=score;
        }
        best=std::max(best,total/(expected.size()-prefix));
    }
    return best;
}
float phrase_similarity(const cv::Mat& ink,const cv::Mat& pattern) {
    // Unwrap the caption in reading order before matching its identifying phrase.
    // Keep faint strokes and the shared line height so descenders do not distort words.
    cv::Mat core;
    cv::threshold(ink,core,100,255,cv::THRESH_BINARY);
    std::vector<cv::Rect> lines;
    int height=0,width=0;
    for (int y=0;y<ink.rows;) {
        if (!cv::countNonZero(core.row(y))) { ++y; continue; }
        const int top=y++;
        while (y<ink.rows && cv::countNonZero(core.row(y))) ++y;
        if (y-top<8) continue;
        const auto line=cv::boundingRect(core.rowRange(top,y))+cv::Point(0,top);
        lines.push_back(line); height=std::max(height,line.height); width+=line.width;
    }
    const auto expected=word_boxes(pattern);
    if (lines.empty() || expected.empty()) return 0;
    int spacing=0;
    for (std::size_t i=1;i<expected.size();++i) spacing+=expected[i].x-expected[i-1].br().x;
    const int gap=std::max(1,int(std::lround(double(spacing)*height/pattern.rows/std::max(std::size_t(1),expected.size()-1))));
    cv::Mat unwrapped(height,width+gap*(lines.size()-1),CV_8UC1,cv::Scalar(0));
    int x=0;
    for (const auto& line:lines) {
        ink(line).copyTo(unwrapped(cv::Rect(x,0,line.width,line.height)));
        x+=line.width+gap;
    }
    cv::copyMakeBorder(unwrapped,unwrapped,1,1,1,1,cv::BORDER_CONSTANT,cv::Scalar(0));
    cv::threshold(unwrapped,core,100,255,cv::THRESH_BINARY);
    const auto words=word_boxes(core);
    float best=0;
    for (std::size_t first=0;first+expected.size()<=words.size();++first) {
        cv::Rect phrase;
        for (std::size_t i=0;i<expected.size();++i) phrase|=words[first+i];
        for (int edge:{0,1}) {
            const auto area=(phrase+cv::Size(edge*2,edge*2)-cv::Point(edge,edge))
                & cv::Rect(0,0,unwrapped.cols,unwrapped.rows);
            best=std::max(best,similarity(unwrapped(area),pattern));
        }
        if (best>=.94f) return best;
    }
    return best;
}
bool interact_key(const Frame& frame,const cv::Rect& box) {
    const cv::Rect inner(box.x+box.width/5,box.y+box.height/10,box.width*3/5,box.height*4/5);
    cv::Mat ink(inner.height,inner.width,CV_8UC1,cv::Scalar(0));
    for (int y=0;y<inner.height;++y) for (int x=0;x<inner.width;++x) {
        const auto i=(std::size_t(inner.y+y)*frame.width+inner.x+x)*4;
        const int r=frame.rgba[i],g=frame.rgba[i+1],b=frame.rgba[i+2];
        if (std::max({r,g,b})<140 && std::max({r,g,b})-std::min({r,g,b})<35) ink.at<unsigned char>(y,x)=255;
    }
    const auto bounds=cv::boundingRect(ink);
    if (bounds.height<box.height*.4 || bounds.width<box.width*.15) return false;
    static const auto pattern=reference(detail::interact_key_width,detail::interact_key_height,detail::interact_key);
    return similarity(ink(bounds),pattern,.05)>=.85f;
}
bool banner_color(const Frame& frame,int x,int y,bool red) {
    const auto i=(std::size_t(y)*frame.width+x)*4;
    const int r=frame.rgba[i],g=frame.rgba[i+1],b=frame.rgba[i+2];
    return red?r>=100 && r>g*1.3 && r>b*1.15:b>=100 && b>r*1.3 && b>g*1.15;
}
struct PromptRegion { Rect bounds; bool key; };
enum class CaptionSearch { none, status, all };
std::optional<Rect> colored_caption(const Frame& frame,CaptionSearch captions);
std::optional<PromptRegion> locate_prompt(const Frame& frame,CaptionSearch captions) {
    if (!frame.valid() || frame.region.x!=0 || frame.region.y!=0 || frame.region.width!=1 || frame.region.height<upper_hud_region.height) return {};
    const int viewport_height=frame.viewport_height();
    cv::Mat light(std::min(frame.height,viewport_height/4),frame.width,CV_8UC1,cv::Scalar(0));
    for (int y=0;y<light.rows;++y) for (int x=frame.width/5;x<frame.width*4/5;++x) {
        const auto i=(std::size_t(y)*frame.width+x)*4;
        const int r=frame.rgba[i],g=frame.rgba[i+1],b=frame.rgba[i+2];
        if (std::min({r,g,b})>=170 && std::max({r,g,b})-std::min({r,g,b})<65) light.at<unsigned char>(y,x)=255;
    }
    std::vector<std::vector<cv::Point>> contours;
    cv::findContours(light,contours,cv::RETR_EXTERNAL,cv::CHAIN_APPROX_SIMPLE);
    std::optional<PromptRegion> found;
    for (const auto& contour:contours) {
        const auto key=cv::boundingRect(contour);
        if (cv::contourArea(contour)<key.area()*.7) continue;
        if (key.height<viewport_height*.018 || key.height>viewport_height*.13 || key.width<key.height*.75 || key.width>key.height*1.3
            || !interact_key(frame,key)) continue;
        const int inset=std::max(2,key.height/12);
        const int left=key.x+key.width+inset,y=key.y,right=frame.width-key.x+inset,height=key.height;
        if (y+height>=frame.height || right>=frame.width || right-left<height*1.5 || right-left>height*18) continue;
        unsigned colored=0;
        for (double dy:{.08,.92}) for (double dx:{.08,.5,.92})
            colored+=banner_color(frame,left+int((right-left)*dx),y+int(height*dy),false)
                || banner_color(frame,left+int((right-left)*dx),y+int(height*dy),true);
        if (colored<4) continue;
        if (found) return {};
        found=PromptRegion{{double(left)/frame.width,double(y)/frame.height,double(right-left)/frame.width,double(height)/frame.height},true};
    }
    if (found || captions==CaptionSearch::none) return found;
    if (const auto panel=colored_caption(frame,captions)) return PromptRegion{*panel,false};
    // Join a HUD border across adjacent rows when scaling breaks its thin edge.
    cv::dilate(light,light,cv::getStructuringElement(cv::MORPH_RECT,{1,3}));
    for (int y=0;y<std::min(light.rows,viewport_height/6);++y) {
        std::vector<std::pair<int,int>> runs;
        const auto* row=light.ptr<unsigned char>(y);
        for (int x=frame.width/5;x<frame.width*4/5;) {
            if (!row[x]) {++x;continue;}
            const int begin=x++;
            // The two HUD bars can touch after rasterization; keep their halves separate.
            while (x<frame.width*4/5 && row[x] && x!=frame.width/2) ++x;
            if (x-begin>=viewport_height*.12 && x-begin<=viewport_height*.6) runs.emplace_back(begin,x);
        }
        for (std::size_t i=1;i<runs.size();++i) {
            const auto [a,b]=runs[i-1];const auto [c,d]=runs[i];
            const double bar_width=((b-a)+(d-c))/2.,bar_height=bar_width/8.2;
            if (std::abs(c-frame.width/2.)>bar_height*.5 || c-b>bar_height*.75
                || std::abs((b-a)-(d-c))>bar_width*.15) continue;
            const double width=bar_width*1.2,height=bar_height*1.8;
            const double x=frame.width/2.-width/2;
            // Either horizontal HUD border may be visible through the scene.
            for (const double top:{y+bar_height*1.08,y+bar_height*.08}) {
                if (top+height>frame.height) continue;
                const Rect region{x/frame.width,top/frame.height,width/frame.width,height/frame.height};
                // Cooldown captions keep the banner below the HUD, but hide the E key.
                if (interaction_cooldown(frame,region)) return PromptRegion{region,false};
                if (captions==CaptionSearch::all) {
                    const auto label=interaction_label(interaction_text_image(frame,region));
                    if (label && label->text=="Collect Pollen") return PromptRegion{region,false};
                }
            }
        }
    }
    return {};
}
bool compact_timer(const cv::Mat& ink,const cv::Mat& strokes) {
    const auto row=first_line(ink,4);
    if (row.empty()) return false;
    const auto words=word_boxes(ink(row),.4);
    if (words.empty()) return false;
    const auto token=words.back()+row.tl();
    if (token.height<4 || token.width<token.height*1.5 || token.width>token.height*4) return false;
    // A short countdown can be written as (32s), with no colon. The two
    // brackets span the text line and curve in opposite directions. At very
    // small sizes their curves can collapse into a one-pixel stroke.
    const auto ends=[&](int y) {
        const int left=std::max(0,token.x-1),right=std::min(ink.cols,token.br().x+1);
        const auto line=cv::boundingRect(strokes(cv::Rect(left,y,right-left,1)));
        return std::pair(line.x,line.br().x);
    };
    const auto [top_left,top_right]=ends(token.y);
    const auto [mid_left,mid_right]=ends(token.y+token.height/2);
    const auto [bottom_left,bottom_right]=ends(token.br().y-1);
    const double edge=std::max(1.,token.height*.45);
    if (mid_right<=mid_left || top_left>edge || bottom_left>edge
        || mid_left>=std::min(top_left,bottom_left) || mid_right<std::max(top_right,bottom_right)) return false;
    std::vector<std::vector<cv::Point>> parts;
    cv::findContours(ink(token),parts,cv::RETR_EXTERNAL,cv::CHAIN_APPROX_SIMPLE);
    return std::any_of(parts.begin(),parts.end(),[&](const auto& part) {
        const auto box=cv::boundingRect(part);
        return box.br().x==token.width && box.width<=token.height*.45 && box.height>=token.height*.8;
    });
}
bool cooldown_caption(const Frame& frame,Rect region) {
    if (!interaction_cooldown(frame,region)) return false;
    const double height=region.height*frame.height,width=region.width*frame.width;
    const int left=std::floor(region.x*frame.width),top=std::floor(region.y*frame.height);
    const int right=std::min(frame.width,int(std::ceil((region.x+region.width)*frame.width)));
    const int bottom=std::min(frame.height,int(std::ceil((region.y+region.height)*frame.height)));
    cv::Mat ink(bottom-top,right-left,CV_8UC1,cv::Scalar(0));
    for (int y=0;y<ink.rows;++y) for (int x=0;x<ink.cols;++x) {
        const auto i=(std::size_t(top+y)*frame.width+left+x)*4;
        const int r=frame.rgba[i],g=frame.rgba[i+1],b=frame.rgba[i+2];
        if (std::min({r,g,b})>180 && std::max({r,g,b})-std::min({r,g,b})<50) ink.at<unsigned char>(y,x)=255;
    }
    std::vector<std::vector<cv::Point>> letters;
    cv::findContours(ink,letters,cv::RETR_EXTERNAL,cv::CHAIN_APPROX_SIMPLE);
    std::vector<cv::Rect> glyphs; int baseline=0;
    for (const auto& glyph:letters) {
        const auto r=cv::boundingRect(glyph);
        if (r.height<height*.12 || r.height>height*.65 || r.width>height*.7) continue;
        glyphs.push_back(r); baseline=std::max(baseline,r.y+r.height);
    }
    cv::Rect timer; unsigned timer_glyphs=0;
    for (const auto& r:glyphs) if (r.y+r.height>=baseline-height*.18) { timer|=r; ++timer_glyphs; }
    if (glyphs.size()<8 || timer_glyphs<3) {
        // Keep the antialiased strokes in a compact banner, where very few
        // pixels reach the bright-core threshold used for full-size timers.
        if (height>24) return false;
        cv::Mat strokes=ink.clone();
        for (int y=1;y<ink.rows-1;++y) for (int x=1;x<ink.cols-1;++x) {
            const auto i=(std::size_t(top+y)*frame.width+left+x)*4;
            const auto brightness=std::min({frame.rgba[i],frame.rgba[i+1],frame.rgba[i+2]});
            ink.at<unsigned char>(y,x)=brightness>=125?255:0;
            strokes.at<unsigned char>(y,x)=brightness>=105?255:0;
        }
        return compact_timer(ink,strokes);
    }
    // The station name may wrap with the timer on the same line. Read the
    // suffix in both cases, retaining the small punctuation around the digits.
    const int padding=std::max(1,int(std::ceil(timer.height*.3)));
    const auto area=(timer+cv::Size(padding*2,padding*2)-cv::Point(padding,padding)) & cv::Rect(0,0,ink.cols,ink.rows);
    cv::Mat line(area.height,area.width,CV_8UC1,cv::Scalar(0));
    // Retain faint antialiased punctuation after locating the line with its
    // bright letters; a low threshold alone merges small caption letters.
    for (int y=0;y<line.rows;++y) for (int x=0;x<line.cols;++x) {
        const auto i=(std::size_t(top+area.y+y)*frame.width+left+area.x+x)*4;
        const int r=frame.rgba[i],g=frame.rgba[i+1],b=frame.rgba[i+2];
        if (std::min({r,g,b})>100 && std::max({r,g,b})-std::min({r,g,b})<120) line.at<unsigned char>(y,x)=255;
    }
    std::vector<std::vector<cv::Point>> marks;
    cv::findContours(line,marks,cv::RETR_EXTERNAL,cv::CHAIN_APPROX_SIMPLE);
    const auto words=word_boxes(line,.3);
    if (words.empty()) return false;
    const auto last_word=words.back();
    std::vector<cv::Rect> parts;
    for (const auto& mark:marks) parts.push_back(cv::boundingRect(mark));
    // Bright dot cores remain separate when antialiased edges touch a digit.
    cv::findContours(ink(area),marks,cv::RETR_EXTERNAL,cv::CHAIN_APPROX_SIMPLE);
    for (const auto& mark:marks) {
        const auto r=cv::boundingRect(mark);
        if (r.height<=timer.height*.3 && r.width<=timer.height*.3) parts.push_back(r);
    }
    for (const auto& a:parts) for (const auto& b:parts) {
        if (a.x<last_word.x || a.height>timer.height*.3 || b.height>timer.height*.3
            || a.width>timer.height*.3 || b.width>timer.height*.3
            || std::abs(a.x+a.width/2.-b.x-b.width/2.)>std::max(1.,timer.height*.1)
            || b.y-a.y<timer.height*.2 || b.y-a.y>std::ceil(timer.height*.65)) continue;
        unsigned before=0,after=0;
        for (const auto& part:parts) if (part.height>=timer.height*.5 && part.x>=last_word.x) {
            before+=part.br().x<=a.x;
            after+=part.x>=a.x+a.width;
        }
        const int tail=timer.x+timer.width-area.x-a.x;
        if (before && after>=2 && tail>=timer.height && tail<=timer.height*4) return true;
    }
    return compact_timer(line,line);
}
std::optional<Rect> colored_panel(const Frame& frame,CaptionSearch captions,cv::Mat colored) {
    // Locate the colored panel independently of the white HUD borders, which can
    // merge into a bright sky. Cooldowns and the empty-bag hive caption have no E key.
    const int viewport_height=frame.viewport_height();
    // Fill letter-sized gaps, then separate a wide banner from narrow contacts
    // with similarly colored scenery. Preserve the original pixels for reading.
    const int line=std::max(3,int(std::ceil(viewport_height*.018)))|1;
    cv::morphologyEx(colored,colored,cv::MORPH_CLOSE,cv::getStructuringElement(cv::MORPH_RECT,{line,1}));
    cv::morphologyEx(colored,colored,cv::MORPH_OPEN,cv::getStructuringElement(cv::MORPH_RECT,{line*3,std::max(1,line/4)|1}));
    std::vector<std::vector<cv::Point>> contours;
    cv::findContours(colored,contours,cv::RETR_EXTERNAL,cv::CHAIN_APPROX_SIMPLE);
    std::vector<Rect> found;
    for (const auto& contour:contours) {
        auto box=cv::boundingRect(contour);
        if (box.height<viewport_height*.018 || box.height>viewport_height*.1 || box.width<box.height*3 || box.width>box.height*14
            || std::abs(box.x+box.width/2.-frame.width/2.)>box.height || box.y<viewport_height*.025) continue;
        // World pixels can touch the panel's edge. Keep the rows supported by
        // its full background instead of extending the crop into the hive.
        int top=box.y,bottom=box.y+box.height;
        while (top<bottom && cv::countNonZero(colored.row(top).colRange(box.x,box.x+box.width))<box.width*.65) ++top;
        while (bottom>top && cv::countNonZero(colored.row(bottom-1).colRange(box.x,box.x+box.width))<box.width*.65) --bottom;
        box.y=top; box.height=bottom-top;
        int left=box.x,right=box.x+box.width;
        while (left<right && cv::countNonZero(colored.col(left).rowRange(top,bottom))<box.height*.8) ++left;
        while (right>left && cv::countNonZero(colored.col(right-1).rowRange(top,bottom))<box.height*.8) --right;
        box.x=left;box.width=right-left;
        if (box.height<viewport_height*.018 || box.width<box.height*3 || cv::contourArea(contour)<box.area()*.8) continue;
        // A solid panel or world geometry is not a text-bearing action banner.
        const Rect region{double(box.x)/frame.width,double(box.y)/frame.height,double(box.width)/frame.width,double(box.height)/frame.height};
        if (cooldown_caption(frame,region)) found.push_back(region);
        else {
            const auto label=interaction_label(interaction_text_image(frame,region),
                captions==CaptionSearch::all?"":"Ant Passes Full");
            if (label) found.push_back(region);
        }

    }
    return found.size()==1?std::optional(found.front()):std::nullopt;
}
std::optional<Rect> colored_caption(const Frame& frame,CaptionSearch captions) {
    // Do not join a red cooldown panel to adjacent blue scenery.
    const int rows=std::min(frame.height,frame.viewport_height()/4);
    cv::Mat red(rows,frame.width,CV_8UC1,cv::Scalar(0)),blue=red.clone();
    for (int y=0;y<rows;++y) for (int x=frame.width/4;x<frame.width*3/4;++x) {
        if (banner_color(frame,x,y,true)) red.at<unsigned char>(y,x)=255;
        else if (banner_color(frame,x,y,false)) blue.at<unsigned char>(y,x)=255;
    }
    if (const auto panel=colored_panel(frame,captions,std::move(red))) return panel;
    return colored_panel(frame,captions,std::move(blue));
}
}
std::optional<Rect> interaction_prompt_region(const Frame& frame) {
    const auto prompt=locate_prompt(frame,CaptionSearch::none);
    return prompt?std::optional(prompt->bounds):std::nullopt;
}
std::optional<Rect> interaction_text_region(const Frame& frame) {
    const auto prompt=locate_prompt(frame,CaptionSearch::all);
    return prompt?std::optional(prompt->bounds):std::nullopt;
}
Reading<InteractionBanner> read_interaction_banner(const Frame& frame,std::uint64_t generation,const HudFeatures*,Reading<TextSnapshot>* caption) {
    if (caption) *caption={};
    if (!frame.valid() || !generation || frame.region.x!=0 || frame.region.y!=0 || frame.region.width!=1 || frame.region.height<upper_hud_region.height) return {};
    Reading<InteractionBanner> result{Knowledge::present,InteractionBanner::none,frame.captured,frame.window,generation};
    // E and the HUD locate the panel even when its color merges into the scenery.
    // Generic readiness needs E, a cooldown, or a recognized capacity notice. Reading unrelated captions
    // here delays negative observations while approaching an interaction pad.
    if (const auto prompt=locate_prompt(frame,caption?CaptionSearch::all:CaptionSearch::status)) {
        // Known captions use the same visual matcher as OCR's prompt crop,
        // but can reach controls while unrelated OCR is still processing.
        const auto label=caption?interaction_label(interaction_text_image(frame,prompt->bounds)):std::optional<TextLine>{};
        if (caption && label) {
            auto line=*label;
            line.pixels.x+=std::floor(prompt->bounds.x*frame.width)-interaction_text_padding;
            line.pixels.y+=std::floor(prompt->bounds.y*frame.height)-interaction_text_padding;
            *caption={Knowledge::present,{frame.width,frame.viewport_height(),{std::move(line)}},frame.captured,frame.window,generation};
        }
        if (prompt->key && !interaction_cooldown(frame,prompt->bounds)) {
            result.value=InteractionBanner::ready;
            return result;
        }
        const auto name=caption?label:interaction_label(interaction_text_image(frame,prompt->bounds));
        if (name && name->text=="Trade Request") return result;
        if (name && name->text=="Ant Passes Full") {
            result.value=InteractionBanner::unavailable;
            return result;
        }
        if (cooldown_caption(frame,prompt->bounds)) {
            result.value=InteractionBanner::cooldown;
            return result;
        }
    }

    return result;
}
bool interaction_cooldown(const Frame& frame,Rect region) {
    if (!frame.valid() || !region.valid() || region.x<0 || region.y<0 || region.x+region.width>1 || region.y+region.height>1) return false;
    unsigned red=0;
    for (double dy:{.12,.88}) for (double dx:{.08,.92}) {
        const auto i=(std::size_t((region.y+region.height*dy)*frame.height)*frame.width
            +std::size_t((region.x+region.width*dx)*frame.width))*4;
        const int r=frame.rgba[i],g=frame.rgba[i+1],b=frame.rgba[i+2];
        red+=r>=100 && r>g*1.3 && r>b*1.15;
    }
    return red>=3;
}
Frame interaction_text_image(const Frame& frame,Rect region) {
    if (!frame.valid() || !region.valid() || region.x<0 || region.y<0 || region.x+region.width>1 || region.y+region.height>1)
        throw std::invalid_argument("Invalid interaction text region");
    const int left=int(std::floor(region.x*frame.width)),top=int(std::floor(region.y*frame.height));
    const int right=std::min(frame.width,int(std::ceil((region.x+region.width)*frame.width)));
    const int bottom=std::min(frame.height,int(std::ceil((region.y+region.height)*frame.height)));
    Frame crop{frame.window,frame.captured,right-left+2*interaction_text_padding,bottom-top+2*interaction_text_padding,{}};
    crop.rgba.assign(std::size_t(crop.width)*crop.height*4,255);
    for (int y=0;y<bottom-top;++y) for (int x=0;x<right-left;++x) {
        const auto from=(std::size_t(y+top)*frame.width+x+left)*4;
        const auto to=(std::size_t(y+interaction_text_padding)*crop.width+x+interaction_text_padding)*4;
        const int r=frame.rgba[from],g=frame.rgba[from+1],b=frame.rgba[from+2];
        // Preserve faint antialiased edges for phrase matching, while keeping
        // the established black/white core used by exact labels.
        const int brightness=std::min({r,g,b}),contrast=std::max({r,g,b})-brightness;
        const auto value=brightness>180 && contrast<50?0:brightness>150 && contrast<100?128:255;
        crop.rgba[to]=crop.rgba[to+1]=crop.rgba[to+2]=value;crop.rgba[to+3]=255;
    }
    // The banner crop can include a thin scenery edge beside it. Remove that
    // edge before finding text lines, including the faint strokes used for
    // prefix matching; otherwise it can join two wrapped lines into one.
    cv::Mat pixels(crop.height,crop.width,CV_8UC4,crop.rgba.data()),ink;
    cv::inRange(pixels,cv::Scalar(0,0,0,255),cv::Scalar(128,128,128,255),ink);
    std::vector<std::vector<cv::Point>> contours;
    cv::findContours(ink,contours,cv::RETR_EXTERNAL,cv::CHAIN_APPROX_SIMPLE);
    for (const auto& contour:contours) {
        const auto box=cv::boundingRect(contour);
        const bool edge=box.x<=interaction_text_padding || box.y<=interaction_text_padding
            || box.br().x>=crop.width-interaction_text_padding || box.br().y>=crop.height-interaction_text_padding;
        if (edge && box.width<box.height*.25)
            cv::drawContours(pixels,std::vector{contour},0,cv::Scalar(255,255,255,255),cv::FILLED);
    }
    return crop;
}
std::optional<TextLine> interaction_label(const Frame& image,const std::string& target) {
    if (!image.valid() || image.width>2048 || image.height>512) return {};
    cv::Mat rgba(image.height,image.width,CV_8UC4,const_cast<std::uint8_t*>(image.rgba.data())),ink;
    cv::inRange(rgba,cv::Scalar(0,0,0,255),cv::Scalar(127,127,127,255),ink);
    const auto first=first_line(ink,std::max(6.,image.height*.12));
    if (first.empty()) return {};
    const auto first_ink=ink(first).clone();
    std::vector<std::vector<cv::Point>> contours;
    cv::findContours(ink,contours,cv::RETR_EXTERNAL,cv::CHAIN_APPROX_SIMPLE);
    int height=0;
    for (const auto& contour:contours) height=std::max(height,cv::boundingRect(contour).height);
    for (const auto& contour:contours) {
        const auto box=cv::boundingRect(contour);
        if (box.height<height*.45)
            cv::drawContours(ink,std::vector{contour},0,cv::Scalar(0),cv::FILLED);
    }
    const auto bounds=cv::boundingRect(ink);
    if (bounds.height<8) return {};
    enum class Match { whole,first_line,phrase,first_word,words };
    struct Label { const char* text; cv::Mat pattern; Match match; float minimum{.9f}; unsigned prefix_words{}; };
    static const std::array labels{
        Label{"Ant Passes Full",reference(detail::ant_pass_full_width,detail::ant_pass_full_height,detail::ant_pass_full),Match::phrase,.85f},
        Label{"Ant Passes Full",reference(detail::ant_pass_full_small_width,detail::ant_pass_full_small_height,detail::ant_pass_full_small),Match::phrase,.85f},
        Label{"Make Honey",reference(detail::make_honey_width,detail::make_honey_height,detail::make_honey),Match::whole},
        Label{"Claim Hive",reference(detail::claim_hive_width,detail::claim_hive_height,detail::claim_hive),Match::whole},
        Label{"Trade Request",reference(detail::trade_request_width,detail::trade_request_height,detail::trade_request),Match::first_line},
        Label{"Trade Request",reference(detail::trade_requests_width,detail::trade_requests_height,detail::trade_requests),Match::phrase,.85f},
        Label{"Trade Request",reference(detail::unlocked_trading_width,detail::unlocked_trading_height,detail::unlocked_trading),Match::phrase},
        Label{"Stop Making Honey",reference(detail::stop_honey_width,detail::stop_honey_height,detail::stop_honey),Match::whole},
        Label{"Collect Pollen",reference(detail::flower_fields_width,detail::flower_fields_height,detail::flower_fields),Match::phrase,.87f},
        Label{"Blue Field Booster",reference(detail::blue_booster_width,detail::blue_booster_height,detail::blue_booster),Match::words,.83f,2},
        Label{"Blue Field Booster",reference(detail::blue_booster_clear_width,detail::blue_booster_clear_height,detail::blue_booster_clear),Match::words,.83f,2},
        Label{"Red Field Booster",reference(detail::red_booster_width,detail::red_booster_height,detail::red_booster),Match::words,.83f,2},
        Label{"Red Field Booster",reference(detail::red_booster_clear_width,detail::red_booster_clear_height,detail::red_booster_clear),Match::words,.83f,2},
        Label{"Field Booster",reference(detail::field_booster_width,detail::field_booster_height,detail::field_booster),Match::words,.81f,2},
        Label{"Field Booster",reference(detail::field_booster_clear_width,detail::field_booster_clear_height,detail::field_booster_clear),Match::words,.81f,2},
        Label{"Harvest",reference(detail::harvest_width,detail::harvest_height,detail::harvest),Match::first_word,.87f},
        Label{"Harvest",reference(detail::harvest_small_width,detail::harvest_small_height,detail::harvest_small),Match::first_word,.87f}};
    std::optional<TextLine> result;
    cv::Mat caption_ink,prefix_ink;
    for (const auto& label:labels) {
        // A requested prefix identifies an action without replacing its full caption for other readers.
        if (target.empty()?label.match==Match::first_word:target!=label.text) continue;
        if (result && result->text==label.text) continue;
        auto area=label.match==Match::first_line || label.match==Match::first_word || label.match==Match::words?first:bounds;
        float prefix_score=0;
        if (label.match==Match::first_word) {
            // At small UI scales entire strokes can be antialiased. Keep them
            // when separating the prefix, instead of splitting its letters.
            if (prefix_ink.empty()) cv::inRange(rgba,cv::Scalar(0,0,0,255),cv::Scalar(128,128,128,255),prefix_ink);
            const auto line=first_line(prefix_ink,std::max(6.,image.height*.12));
            if (line.empty()) continue;
            // At tiny sizes letter gaps occupy a larger fraction of the line
            // height. Score both segmentations against the same word template.
            for (const double gap:{.25,.4}) {
                const auto words=word_boxes(prefix_ink(line),gap);
                if (words.empty()) continue;
                const auto candidate=words.front()+line.tl();
                const auto score=similarity(prefix_ink(candidate),label.pattern);
                if (score>prefix_score) { prefix_score=score;area=candidate; }
            }
        }
        if ((label.match==Match::phrase || label.match==Match::first_line) && caption_ink.empty()) {
            cv::extractChannel(rgba,caption_ink,0);cv::bitwise_not(caption_ink,caption_ink);
        }
        const auto score=label.match==Match::first_word?prefix_score
            :label.match==Match::words?words_similarity(first_ink,label.pattern,label.prefix_words)
            :label.match==Match::phrase?phrase_similarity(caption_ink,label.pattern)
            :similarity(label.match==Match::first_line?caption_ink(first):ink(area),label.pattern);
        if (score<label.minimum) continue;
        if (result) return {};
        result=TextLine{label.text,{double(area.x),double(area.y),double(area.width),double(area.height)},std::clamp(score,0.f,1.f)};
    }
    return result;
}
}
