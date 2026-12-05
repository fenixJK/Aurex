#include <QImageReader>
#include "report.hpp"
#include <QFont>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace hive::reporting {
namespace {

struct Palette {
    QColor background,panel,border,heading;
    QColor foreground{"#e6eeee"},muted{"#a1b7bd"},subtle{"#8ba3ac"};
    QColor grid{"#435c66"},grid_secondary{"#364e58"},grid_vertical{"#3d5660"},track{"#2b3e44"},divider{"#2a3c43"};
    bool light{};
    QColor ink(QColor color) const {
        if (!light) return color;
        const auto luminance=[](QColor c) {
            const auto linear=[](double v) { return v<=.04045?v/12.92:std::pow((v+.055)/1.055,2.4); };
            return .2126*linear(c.redF())+.7152*linear(c.greenF())+.0722*linear(c.blueF());
        };
        const auto surface=std::min(luminance(background),luminance(panel));
        while ((surface+.05)/(luminance(color)+.05)<4.5) color=color.darker(110);
        return color;
    }
};
Palette palette(ReportTheme theme) {
    switch (theme) {
    case ReportTheme::midnight:return {"#141827","#202638","#3a445a","#a6b9e8"};
    case ReportTheme::graphite:return {"#17191c","#25282d","#41464e","#c9d1da"};
    case ReportTheme::black:return {"#08090b","#14161a","#30343b","#f0f2f5",
        "#e8ebf0","#b8bdc7","#969eac","#3b424d","#303641","#343b46","#2b3039","#292f38"};
    case ReportTheme::plum:return {"#201824","#302435","#58425f","#e4b7ec",
        "#f0e7f2","#c8b3ce","#af96b7","#67516f","#503d57","#5b4663","#4e3b55","#4b3752"};
    case ReportTheme::paper:return {"#f3f4f6","#ffffff","#d1d5db","#283447",
        "#202b3b","#4f5d6e","#5d6a7a","#c5ccd5","#d7dde5","#d1d7e0","#e2e7ed","#d7dde5",true};
    default:return {"#101d23","#17282e","#2a3c43","#e7cc8f"};
    }
}
QColor accent(int index,const Palette& palette) {
    static const QColor colors[]{"#91d2b6","#e9be6b","#8aace0","#bb9ddd","#e69b8e","#70c8d2","#d6d68c","#d995c6","#78b8a4","#d4a57c","#a5a6e4","#b2c1c8"};
    return palette.ink(colors[index%12]);
}
void font(QPainter& painter,int size,bool bold=false) {
    QFont value=painter.font(); value.setPixelSize(size); value.setWeight(bold?QFont::DemiBold:QFont::Normal); painter.setFont(value);
}
void text(QPainter& painter,QRectF rect,QString value,int size,QColor color,bool bold=false,int alignment=Qt::AlignLeft|Qt::AlignVCenter) {
    font(painter,size,bold); painter.setPen(color);
    value=redact(value).simplified(); painter.drawText(rect,alignment,painter.fontMetrics().elidedText(value,Qt::ElideRight,int(rect.width())));
}
void card(QPainter& painter,QRectF rect,const Palette& colors) {
    painter.setPen(colors.border); painter.setBrush(colors.panel); painter.drawRoundedRect(rect,14,14);
}
void bar(QPainter& painter,QRectF rect,std::optional<double> value,QColor color,const Palette& colors) {
    painter.setPen(Qt::NoPen); painter.setBrush(colors.track); painter.drawRoundedRect(rect,rect.height()/2,rect.height()/2);
    if (value && std::isfinite(*value)) {
        const auto width=rect.width()*std::clamp(*value,0.,100.)/100.;
        if (width>0) { rect.setWidth(width); painter.setBrush(color); painter.drawRoundedRect(rect,rect.height()/2,rect.height()/2); }
    }
}
}
const QList<ReportThemeChoice>& report_themes() {
    static const QList<ReportThemeChoice> choices=[] {
        QList<ReportThemeChoice> result;
        for (const auto& [id,name]:std::initializer_list<std::pair<ReportTheme,const char*>>{
            {ReportTheme::forest,"Forest (default)"},{ReportTheme::midnight,"Midnight"},
            {ReportTheme::graphite,"Graphite"},{ReportTheme::black,"Black"},
            {ReportTheme::plum,"Plum"},{ReportTheme::paper,"Paper"}})
            result.append({id,QString::fromUtf8(name),palette(id).background});
        return result;
    }();
    return choices;
}
bool supported_report_theme(ReportTheme theme) {
    const auto& choices=report_themes();
    return std::any_of(choices.begin(),choices.end(),[&](const auto& choice) { return choice.id==theme; });
}
QString redact(QString value) {
    static const QRegularExpression links(R"((?:https?://|roblox://|aurex://join/)[^\s<>"']+)",QRegularExpression::CaseInsensitiveOption);
    return value.replace(links,"[link]");
}
QString duration(qint64 milliseconds) {
    const auto seconds=std::max<qint64>(0,milliseconds)/1000;
    if (seconds<60) return QString("%1s").arg(seconds);
    const auto minutes=seconds/60;
    if (minutes<60) return seconds%60?QString("%1m %2s").arg(minutes).arg(seconds%60):QString("%1m").arg(minutes);
    return minutes%60?QString("%1h %2m").arg(minutes/60).arg(minutes%60):QString("%1h").arg(minutes/60);
}
QString gather_run_summary(const GatherTotals& totals) {
    const auto runs=totals.bag_limits+totals.time_limits;
    if (!runs) return {};
    return QString("%1 · %2 reached bag limit · %3 reached time limit")
        .arg(duration(totals.milliseconds/runs)).arg(totals.bag_limits).arg(totals.time_limits);
}
QString amount(double value) {
    if (!std::isfinite(value)) return "—";
    static const QStringList suffixes{"","K","M","B","T","Qa"};
    int unit=0; while (std::abs(value)>=1000 && unit+1<suffixes.size()) { value/=1000; ++unit; }
    auto result=QString::number(value,'f',unit?2:0);
    if (unit) { while (result.endsWith('0')) result.chop(1); if (result.endsWith('.')) result.chop(1); }
    return result+suffixes[unit];
}
namespace {
void plot_line(QPainter& p,QRectF plot,const QList<Sample>& samples,qint64 window,double low,double high,QColor color,std::optional<double> Sample::* value=&Sample::percent) {
    QPainterPath path; bool connected=false; qint64 last=-1;
    for (const auto& point:samples) {
        const auto& reading=point.*value;
        if (!reading || !std::isfinite(*reading)) { connected=false; continue; }
        const QPointF xy(plot.left()+plot.width()*std::clamp(double(point.at)/std::max<qint64>(1,window),0.,1.),
                         plot.bottom()-plot.height()*std::clamp((*reading-low)/(high-low),0.,1.));
        if (!connected || point.at-last>30000) path.moveTo(xy); else path.lineTo(xy);
        last=point.at; connected=true;
    }
    p.setPen(QPen(color,1.6)); p.setBrush(Qt::NoBrush); p.drawPath(path);
}
void time_axis(QPainter& p,QRectF plot,qint64 window,const QDateTime& end,const Palette& colors) {
    if (window<=0) return;
    for (int i=0;i<=4;++i) {
        const auto alignment=(i==0?Qt::AlignLeft:i==4?Qt::AlignRight:Qt::AlignHCenter)|Qt::AlignVCenter;
        const auto x=plot.left()+plot.width()*i/4-(i==0?0:i==4?80:40);
        text(p,{x,plot.bottom()+6,80,18},end.addMSecs(window*i/4-window).toString("HH:mm"),11,colors.subtle,false,alignment);
    }
}
struct HoneyScale { double low{},high{1}; bool observed{}; };
HoneyScale honey_scale(const Report& report) {
    HoneyScale scale;
    auto& [low,high,honey]=scale;
    for (const auto& point:report.honey.rates) if (point.percent && std::isfinite(*point.percent)) {
        low=std::min(low,*point.percent); high=std::max(high,*point.percent); honey=true;
    }
    const double magnitude=std::pow(10.,std::floor(std::log10(high-low)));
    low=std::floor(low/magnitude)*magnitude;
    high=std::ceil(high/magnitude)*magnitude;
    return scale;
}
void honey_backpack_chart(QPainter& p,QRectF plot,const Report& report,const HoneyScale& scale,const Palette& colors) {
    const auto [low,high,honey]=scale;
    const bool backpack=std::any_of(report.trend.begin(),report.trend.end(),[](const auto& point) { return point.percent && std::isfinite(*point.percent); });
    for (int i=0;i<3;++i) {
        const auto y=plot.top()+i*plot.height()/2;
        p.setPen(colors.grid); p.drawLine(QPointF(plot.left(),y),QPointF(plot.right(),y));
        text(p,{plot.left()-48,y-9,40,18},QString::number(100-i*50)+"%",11,accent(0,colors),false,Qt::AlignRight|Qt::AlignVCenter);
        if (honey) text(p,{plot.right()+6,y-9,960-plot.right()-6,18},amount(high-i*(high-low)/2),11,accent(1,colors),false,Qt::AlignRight|Qt::AlignVCenter);
    }
    for (int i=1;i<4;++i) {
        const auto x=plot.left()+plot.width()*i/4;
        p.setPen(QPen(colors.grid_vertical,1,Qt::DashLine)); p.drawLine(QPointF(x,plot.top()),QPointF(x,plot.bottom()));
    }
    p.save(); p.setClipRect(plot); p.setPen(Qt::NoPen); p.setRenderHint(QPainter::Antialiasing,false);
    QLinearGradient fill(plot.topLeft(),plot.bottomLeft());
    fill.setColorAt(0,accent(1,colors)); fill.setColorAt(1,colors.ink(QColor("#857043"))); p.setBrush(fill);
    qint64 previous=0;
    for (const auto& point:report.honey.rates) {
        const auto elapsed=point.at-previous; previous=point.at;
        if (!point.percent || !std::isfinite(*point.percent) || *point.percent<=0 || report.window_ms<=0) continue;
        const auto x=plot.left()+plot.width()*double(point.at)/report.window_ms;
        const auto height=plot.height()*std::clamp((*point.percent-low)/(high-low),0.,1.);
        const auto width=std::clamp(plot.width()*double(std::max<qint64>(0,elapsed))/report.window_ms,.5,plot.width());
        p.drawRect(QRectF(x-width,plot.bottom()-height,width,height));
    }
    p.restore();
    plot_line(p,plot,report.trend,report.window_ms,0,100,accent(0,colors));
    if (!honey && !backpack) text(p,plot,"Waiting for readings",15,colors.subtle,false,Qt::AlignCenter);
}
void activity_pie(QPainter& p,QRectF area,const Report& report,const Palette& colors) {
    qint64 total=0;for(const auto& item:report.activities)total+=std::max(qint64(0),item.milliseconds);
    const QRectF pie(area.left()+std::max(0.,(area.width()-276)/2),area.center().y()-30,66,66);
    const QRectF inner=pie.adjusted(12,12,-12,-12);
    const double share_x=area.right()-30,time_x=share_x-58,label_x=pie.right()+18;
    text(p,{pie.left(),area.top(),90,18},"Activity",12,colors.muted);
    text(p,{time_x,area.top(),54,18},"Time",10,colors.subtle,false,Qt::AlignRight|Qt::AlignVCenter);
    text(p,{share_x,area.top(),30,18},"Share",10,colors.subtle,false,Qt::AlignRight|Qt::AlignVCenter);
    QPainterPath ring;ring.addEllipse(pie);ring.addEllipse(inner);ring.setFillRule(Qt::OddEvenFill);
    p.save();p.setClipPath(ring);p.setPen(Qt::NoPen);p.setBrush(colors.track);p.drawEllipse(pie);
    double angle=90;
    for(qsizetype i=0;i<report.activities.size();++i) {
        const double fraction=total?double(std::max(qint64(0),report.activities[i].milliseconds))/total:0.;
        p.setPen(QPen(colors.panel,1));p.setBrush(accent(i,colors));
        p.drawPie(pie,int(std::lround(angle*16)),-int(std::lround(fraction*360*16)));angle-=fraction*360;
    }
    p.restore();
    text(p,{inner.left(),pie.center().y()-17,inner.width(),24},duration(report.window_ms),duration(report.window_ms).size()>3?11:18,colors.foreground,true,Qt::AlignCenter);
    text(p,{inner.left(),pie.center().y()+5,inner.width(),14},"report",9,colors.subtle,false,Qt::AlignCenter);
    if (report.activities.empty()) text(p,{label_x,pie.top(),area.right()-label_x,pie.height()},"No activity recorded",11,colors.subtle);
    const double row_height=std::min(22.,(area.height()-24)/std::max(1,static_cast<int>(report.activities.size())));
    const double top=pie.center().y()-row_height*report.activities.size()/2;
    for(qsizetype i=0;i<report.activities.size();++i) {
        const auto& item=report.activities[i];const double fraction=total?double(std::max(qint64(0),item.milliseconds))/total:0.;
        const double y=top+i*row_height;
        p.fillRect(QRectF(label_x-12,y+(row_height-7)/2,7,7),accent(i,colors));
        text(p,{label_x,y,std::max(0.,time_x-label_x-4),row_height},item.name,11,colors.muted);
        text(p,{time_x,y,54,row_height},duration(item.milliseconds),11,colors.foreground,true,Qt::AlignRight|Qt::AlignVCenter);
        text(p,{share_x,y,30,row_height},QString::number(std::lround(fraction*100))+"%",11,colors.muted,false,Qt::AlignRight|Qt::AlignVCenter);
    }
}
void nectar_summary(QPainter& p,QRectF area,const QList<GaugeHistory>& nectar,const Palette& colors) {
    const auto count=nectar.size();if(!count)return;
    const double cell=area.width()/count;
    for(qsizetype i=0;i<count;++i) {
        const auto& gauge=nectar[i].current;const double x=area.left()+i*cell;
        const auto color=gauge.color.isValid()?colors.ink(gauge.color):accent(i,colors);
        const QRectF ring(x+(cell-36)/2,area.top()+3,36,36);
        p.save();p.setBrush(Qt::NoBrush);p.setPen(QPen(colors.track,3.5));p.drawEllipse(ring);
        const bool known=gauge.percent && std::isfinite(*gauge.percent) && *gauge.percent>=0 && *gauge.percent<=100;
        if(known) {
            p.setPen(QPen(color,3.5,Qt::SolidLine,Qt::RoundCap));
            p.drawArc(ring,90*16,-int(std::lround(std::clamp(*gauge.percent,0.,100.)*3.6*16)));
        }
        p.restore();
        const auto& icon=gauge.icon;
        if(!icon.isNull()) {
            const auto size=icon.size().scaled(22,22,Qt::KeepAspectRatio);
            p.drawImage(QRectF(ring.center().x()-size.width()/2.,ring.center().y()-size.height()/2.,size.width(),size.height()),icon);
        }
        if(icon.isNull()) text(p,ring,gauge.name.left(3),11,colors.muted,true,Qt::AlignCenter);
        text(p,{x,area.top()+41,cell,17},known?(gauge.estimated?"~":"")+QString::number(*gauge.percent,'f',0)+"%":"—",12,colors.foreground,false,Qt::AlignCenter);
    }
}
void buff_symbol(QPainter& p,QRectF area,int index,QColor color) {
    p.save();p.translate(area.topLeft());p.scale(area.width()/24.,area.height()/24.);
    p.setPen(QPen(color,1.5,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));p.setBrush(Qt::NoBrush);
    QPainterPath path;
    switch(index) {
    case 0:
        p.drawEllipse(QRectF(2,2,20,20));path.moveTo(12,6);path.lineTo(12,12);path.lineTo(16,14);break;
    case 1:
        p.drawEllipse(QRectF(5,2,14,17));path.moveTo(12,19);path.lineTo(10,21);path.lineTo(14,21);
        path.moveTo(12,21);path.cubicTo(10,22,13,23,15,23);break;
    case 2:
        p.drawEllipse(QRectF(2,9,12,12));p.drawEllipse(QRectF(14,5,8,8));p.drawEllipse(QRectF(8,1,5,5));break;
    case 3:
        path.moveTo(12,2);path.cubicTo(7,2,3,11,3,15);path.cubicTo(3,24,21,24,21,15);
        path.cubicTo(21,11,17,2,12,2);break;
    default:
        for(int y:{5,12,19}) {path.moveTo(2,y);path.cubicTo(5,y-4,8,y+4,12,y);path.cubicTo(16,y-4,19,y+4,22,y);}
    }
    p.drawPath(path);p.restore();
}
void current_buffs(QPainter& p,QRectF area,const Report& report,const Palette& colors) {
    static const std::array<QString,5> ids{"clock","balloon","bloat","mondo","tide"};
    const double cell=area.width()/ids.size();
    for(int i=0;i<int(ids.size());++i) {
        const double center=area.left()+(i+.5)*cell;
        const QRectF icon_area(center-12,area.top(),24,24);
        const auto icon=report.appearance.game_buff_icons?report_icon("current-buffs/"+ids[i]):QImage{};
        if(!icon.isNull()) p.drawImage(icon_area,icon);
        else buff_symbol(p,icon_area,i,colors.muted);
        const auto value=report.snapshot.buff_values.value(ids[i]);
        const QString label=value && std::isfinite(*value) && *value>=0
            ?QString("×%1").arg(QString::number(*value,'f',(i==2 || i==4)?2:0)):QString("—");
        text(p,{center-cell/2,area.top()+27,cell,18},label,12,colors.foreground,false,Qt::AlignCenter);
    }
}
bool visible_metric(const Metric& metric) {
    return metric.progress.has_value() || !metric.icon.isNull() || !metric.icon_value.isEmpty();
}
double buff_ceiling(const GaugeHistory& trace) {
    const auto maximum=std::max(1.,trace.current.level->maximum);
    if (maximum<=10 || !trace.peak) return maximum;
    const auto peak=std::clamp(*trace.peak,1.,maximum);
    const auto magnitude=std::pow(10.,std::floor(std::log10(peak)));
    for (double step:{1.,2.,5.,10.})
        if (step*magnitude>=peak) return std::min(maximum,std::max(10.,step*magnitude));
    return maximum;
}
void activity_strip(QPainter& p,QRectF plot,const QList<Sample>& samples,qint64 window,QColor color) {
    p.save(); p.setRenderHint(QPainter::Antialiasing,false);
    p.setPen(Qt::NoPen); p.setBrush(color);
    for (qsizetype i=0;i<samples.size();++i) {
        const auto& point=samples[i];
        if (!point.level || *point.level<=0) continue;
        const auto next=i+1<samples.size()?samples[i+1].at:point.at;
        const auto end=next-point.at<=30000 && i+1<samples.size() && samples[i+1].level?next:point.at;
        const auto x=plot.left()+plot.width()*std::clamp(double(point.at)/std::max<qint64>(1,window),0.,1.);
        const auto right=plot.left()+plot.width()*std::clamp(double(end)/std::max<qint64>(1,window),0.,1.);
        p.drawRect(QRectF(x,plot.top(),std::min(std::max(1.,right-x),plot.right()-x),plot.height()));
    }
    p.restore();
}
struct BuffRow {
    QList<const GaugeHistory*> traces;
    double top{},height{},ceiling{};
};
QList<BuffRow> buff_rows(const QList<const GaugeHistory*>& buffs,double top,int height) {
    QList<BuffRow> rows;
    for (const auto* trace:buffs) {
        const auto& group=trace->current.chart_group;
        auto row=std::find_if(rows.begin(),rows.end(),[&](const auto& row) {
            return !group.isEmpty() && row.traces.front()->current.chart_group==group
                && row.traces.front()->current.level->maximum==trace->current.level->maximum;
        });
        if (row==rows.end()) rows.append({{trace}});
        else row->traces.append(trace);
    }
    for (auto& row:rows)
        for (const auto* trace:row.traces) row.ceiling=std::max(row.ceiling,buff_ceiling(*trace));
    std::stable_partition(rows.begin(),rows.end(),[](const auto& row) { return row.ceiling!=1; });
    for (auto& row:rows) {
        row.top=top;
        row.height=row.ceiling==1?44:row.traces.front()->current.level->maximum>10?66:58;
        row.height=std::max(row.height,14.*row.traces.size()+16);
        row.height=std::max(row.height*std::clamp(height,75,150)/100.,14.*row.traces.size()+(row.ceiling==1?24:34));
        top+=row.height;
    }
    return rows;
}

}
QList<CounterResult> summarize(const Report& report,const Section& section) {
    QList<CounterResult> result;
    const auto add=[](std::uint64_t a,std::uint64_t b) { return a+std::min(b,std::numeric_limits<std::uint64_t>::max()-a); };
    for (const auto& count:report.counts.value(section.id.isEmpty()?section.name:section.id)) {
        const auto label=count.summary.isEmpty()?QString("Completed"):count.summary;
        auto found=std::find_if(result.begin(),result.end(),[&](const auto& group) { return group.label==label; });
        if (found==result.end()) result.append({label,count.period,count.session});
        else { found->period=add(found->period,count.period); found->session=add(found->session,count.session); }
    }
    if (result.size()>2) {
        CounterResult other{"Other"};
        while (result.size()>1) { const auto count=result.takeLast(); other.period=add(other.period,count.period); other.session=add(other.session,count.session); }
        result.append(other);
    }
    return result;
}
QImage load_report_background(const QString& path) {
    if (path.isEmpty()) return {};
    QImageReader reader(path); reader.setAutoTransform(true);
    if (reader.size().width()>2048 || reader.size().height()>2048)
        reader.setScaledSize(reader.size().scaled(2048,2048,Qt::KeepAspectRatio));
    return reader.read();
}
QRectF report_background_crop(QSize image,QSize report,const ReportAppearance& style) {
    if (image.isEmpty() || report.isEmpty()) return {};
    const double scale=std::max(double(report.width())/image.width(),double(report.height())/image.height())
        *std::clamp(style.background_zoom,ReportAppearance::min_background_zoom,ReportAppearance::max_background_zoom)/100.;
    const QSizeF crop(report.width()/scale,report.height()/scale);
    const auto position=[](double value) { return std::isfinite(value)?std::clamp(value,0.,1.):.5; };
    return {(image.width()-crop.width())*position(style.background_x),
        (image.height()-crop.height())*position(style.background_y),crop.width(),crop.height()};
}
QImage render_report(const Report& report,const QImage* cached_background) {
    constexpr int width=1000,margin=24,content=952;
    const auto& snapshot=report.snapshot;
    const auto end=report.created.addMSecs(-report.window_age_ms);
    QList<const GaugeHistory*> buffs;
    for (const auto& trace:report.buffs)
        if (trace.current.level)
            buffs.append(&trace);
    const auto& style=report.appearance; auto colors=palette(style.theme);
    const bool nectar_visible=style.nectar && !report.nectar.empty();
    const auto gather_summary=gather_run_summary(report.gathering);
    const int summary_body=std::max(132,style.activity?48+14*int(report.activities.size()):0);
    const int summary_height=summary_body+(gather_summary.isEmpty()?0:27);
    const int chart_y=50+summary_height+12,buffs_y=chart_y+144;
    const auto rows=buff_rows(buffs,buffs_y+20,style.chart_height);
    const double plot_left=std::any_of(buffs.begin(),buffs.end(),[](const auto* trace) { return trace->current.icon.isNull(); })?144:92;
    QList<const Section*> panels;
    for (const auto& section:snapshot.sections)
        if (style.modules && std::any_of(section.metrics.begin(),section.metrics.end(),visible_metric)) panels.append(&section);
    QList<int> detail_heights;
    for (const auto* section:panels.first(std::min(qsizetype(4),panels.size()))) {
        int height=32,count=0;
        for(const auto& metric:section->metrics) if(visible_metric(metric) && count++<6)
            height+=metric.icon.isNull()?48:40;
        detail_heights.append(height);
    }
    const int chart_bottom=rows.empty()?buffs_y-12:int(rows.back().top+rows.back().height-(rows.back().ceiling==1?8:18));
    const int buff_height=chart_bottom-buffs_y+36;
    const int details_y=buffs_y+buff_height+12;
    QList<CounterResult> counts;
    for (const auto& section:snapshot.sections) for (auto count:summarize(report,section)) {
        count.label=section.name+(count.label=="Completed"?QString{}:" · "+count.label.toLower()); counts.append(count);
    }
    for (const auto& count:report.counts.value({})) if (count.session || count.period) counts.append(count);
    const int shown=style.totals?std::min(10,int(counts.size())):0;
    const int stats_height=shown?38+shown*22:0;
    if(shown)detail_heights.append(stats_height);
    QList<QRectF> details;int bottom=details_y;
    const qsizetype columns=detail_heights.size()==4?2:3;
    for(qsizetype first=0;first<detail_heights.size();first+=columns) {
        const auto count=std::min(columns,detail_heights.size()-first);
        int height=0;for(qsizetype i=0;i<count;++i)height=std::max(height,detail_heights[first+i]);
        const auto cell=(content-12.*(count-1))/count;
        for(qsizetype i=0;i<count;++i)details.append({margin+i*(cell+12),double(bottom),cell,double(height)});
        bottom+=height+12;
    }
    if(!details.empty())bottom-=12;
    const bool partial=report.tracked_ms+30000<report.session_ms;
    QStringList notes;
    if (report.alerts) notes.append(QString("%1 alerts").arg(report.alerts));
    if (partial) notes.append("Tracked "+duration(report.tracked_ms)+" of this session");
    else if (report.honey.baseline_delay>30000) notes.append("Honey starts "+duration(report.honey.baseline_delay)+" into the session");
    if (report.honey.current && report.honey.current_age_ms>2*sample_interval_ms)
        notes.append("Honey last read "+duration(report.honey.current_age_ms)+" ago");
    if (std::any_of(buffs.begin(),buffs.end(),[&](const auto* trace) { return report.window_ms && trace->observed_ms<report.window_ms*9/10; }))
        notes.append("* Uptime uses readable samples; gaps are unknown");
    if (panels.size()>4 || (style.totals && counts.size()>shown)) notes.append("Additional activity omitted");
    QImage image(width,bottom+18+(notes.empty()?0:20),QImage::Format_RGB32); image.fill(colors.background);
    QPainter p(&image); p.setRenderHints(QPainter::Antialiasing|QPainter::TextAntialiasing|QPainter::SmoothPixmapTransform);
    const auto uptime=[&](const GaugeHistory& trace) {
        const bool incomplete=report.window_ms && trace.observed_ms<report.window_ms*9/10;
        return trace.observed_ms?QString::number(100.*trace.active_ms/trace.observed_ms,'f',0)+"%"+(incomplete?"*":""):QString("—");
    };
    const auto rate_scale=honey_scale(report);
    double value_width=38;
    const auto fit_value=[&](const QString& label,int size,bool bold=false) {
        font(p,size,bold);
        value_width=std::max(value_width,double(p.fontMetrics().horizontalAdvance(label)+2));
    };
    if (rate_scale.observed)
        for (int i=0;i<3;++i) fit_value(amount(rate_scale.high-i*(rate_scale.high-rate_scale.low)/2),11);
    for (const auto& row:rows) {
        const bool grouped=row.traces.size()>1;
        for (const auto* trace:row.traces)
            fit_value((grouped?trace->current.name.left(1)+" ":QString{})+uptime(*trace),grouped?10:12,true);
    }
    const double value_left=960-value_width,plot_width=value_left-6-plot_left;
    if (!style.background_image.isEmpty()) {
        const auto background=cached_background?*cached_background:load_report_background(style.background_image);
        if (!background.isNull()) {
            const auto crop=report_background_crop(background.size(),image.size(),style);
            const auto scale=image.width()/crop.width();
            // Below 100%, leave the theme visible around the smaller image.
            p.drawImage(QRectF(-crop.x()*scale,-crop.y()*scale,background.width()*scale,background.height()*scale),background);
            auto shade=colors.background; shade.setAlpha(std::clamp(style.background_fade,0,100)*255/100); p.fillRect(image.rect(),shade);
            colors.panel.setAlpha(175+std::clamp(style.background_fade,0,100)*80/100);
        }
    }
    p.fillRect(0,0,width,4,colors.heading);
    text(p,{margin,13,160,28},"AUREX",22,colors.heading,true);
    const auto period=end.addMSecs(-report.window_ms).toString("d MMM · HH:mm")+" – "+end.toString("HH:mm");
    text(p,{195,15,420,24},period,14,colors.muted);
    text(p,{756,15,220,24},"Session "+duration(report.session_ms),14,colors.muted,false,Qt::AlignRight|Qt::AlignVCenter);
    const auto money=[](auto value) { return value?amount(double(*value)):QString("—"); };
    const auto gain=[&](auto value) { return value && *value>0?"+"+money(value):money(value); };
    card(p,{margin,50,content,double(summary_height)},colors);
    const QStringList labels{"Hourly average",report.honey.current_age_ms>2*sample_interval_ms?"Last known honey":"Current honey","Honey · "+duration(report.window_ms),partial?"Tracked session gain":"Session gain"};
    const QStringList values{money(report.honey.hourly),money(report.honey.current),gain(report.honey.period),gain(report.honey.session)};
    for (int i=0;i<4;++i) {
        const double honey_width=style.activity?276:440;
        const double cell=honey_width/2;
        const double x=margin+18+(i%2)*cell;
        const double y=59+(i/2)*57;
        text(p,{x,y,cell-10,19},labels[i],12,colors.muted);
        text(p,{x,y+20,cell-10,30},values[i],25,i==0?accent(1,colors):i==2?accent(report.honey.period && *report.honey.period<0?4:0,colors):colors.foreground,true);
    }
    {
        p.setPen(colors.divider);
        const double divider=style.activity?324:496;
        p.drawLine(QPointF(divider,66),QPointF(divider,50+summary_body-16));
        if(style.activity)
            p.drawLine(QPointF(634,66),QPointF(634,50+summary_body-16));
        if(style.activity) activity_pie(p,{342,62,276,double(summary_body-24)},report,colors);
        const QRectF readings=style.activity?QRectF(646,57,314,summary_body-14):QRectF(516,57,440,summary_body-14);
        if(nectar_visible) {
            nectar_summary(p,readings,report.nectar,colors);
            p.setPen(colors.divider);p.drawLine(QPointF(readings.left(),readings.top()+62),QPointF(readings.right(),readings.top()+62));
        }
        current_buffs(p,{readings.left(),nectar_visible?readings.top()+68:readings.center().y()-23,readings.width(),45},report,colors);
    }
    if (!gather_summary.isEmpty()) {
        const double y=50+summary_body;
        p.setPen(colors.divider); p.drawLine(QPointF(margin+18,y),QPointF(margin+content-18,y));
        text(p,{margin+18,y+3,content-36,21},"Avg. gather time · "+gather_summary,13,colors.foreground);
    }
    card(p,{margin,double(chart_y),content,double(buffs_y+buff_height-chart_y)},colors);
    for (int i=0;i<2;++i) {
        const double x=40+i*122;
        if (i) {
            p.fillRect(QRectF(x,chart_y+16,3,8),accent(i,colors)); p.fillRect(QRectF(x+5,chart_y+12,3,12),accent(i,colors)); p.fillRect(QRectF(x+10,chart_y+18,3,6),accent(i,colors));
        } else { p.setPen(QPen(accent(i,colors),2)); p.drawLine(QPointF(x,chart_y+20),QPointF(x+16,chart_y+20)); }
        text(p,{x+23,double(chart_y+9),160,22},i?"Honey / sec (avg)":"Backpack",12,accent(i,colors));
    }
    honey_backpack_chart(p,{plot_left,double(chart_y+42),plot_width,90},report,rate_scale,colors);
    if (!rows.empty()) {
        p.setPen(colors.divider); p.drawLine(QPointF(40,buffs_y),QPointF(960,buffs_y));
        text(p,{value_left,double(buffs_y+2),value_width,18},"Uptime",10,colors.subtle,false,Qt::AlignRight|Qt::AlignVCenter);
    }
    for (qsizetype i=0;i<rows.size();++i) {
        const auto& row=rows[i];
        const bool binary=row.ceiling==1,grouped=row.traces.size()>1;
        const double y=row.top,height=row.height-(binary?8:18);
        const double band_height=binary?18.*std::clamp(style.chart_height,75,150)/100.:height;
        const QRectF plot(plot_left,y+(height-band_height)/2,plot_width,band_height);
        const double high=row.ceiling;
        for (int grid=0;grid<3;++grid) {
            if (binary && grid==1) continue;
            const auto gy=plot.top()+grid*plot.height()/2;
            p.setPen(QPen((grid==1?colors.grid_secondary:colors.grid),1));
            p.drawLine(QPointF(plot.left(),gy),QPointF(plot.right(),gy));
        }
        for (int tick=1;tick<4;++tick) {
            const auto x=plot.left()+plot.width()*tick/4;
            p.setPen(QPen(colors.grid_vertical,1,Qt::DashLine)); p.drawLine(QPointF(x,plot.top()),QPointF(x,plot.bottom()));
        }
        bool observed=false;
        for (qsizetype j=0;j<row.traces.size();++j) {
            const auto& trace=*row.traces[j];
            const auto color=trace.current.color.isValid()?colors.ink(trace.current.color):accent(i+j,colors);
            if (binary) activity_strip(p,plot,trace.samples,report.window_ms,color);
            else plot_line(p,plot,trace.samples,report.window_ms,0,high,color,&Sample::level);
            observed|=trace.peak.has_value();
            const auto center=y+height/2,label_height=std::min(36.,height);
            if (trace.current.icon.isNull()) {
                text(p,{36,grouped?y+14*j:center-label_height/2,double(plot_left-44),grouped?14.:label_height},trace.current.name,11,color,true);
            } else {
                const auto size=trace.current.icon.size().scaled(36,int(label_height),Qt::KeepAspectRatio);
                p.save();
                if (grouped) p.setClipRect(QRectF(42+36.*j/row.traces.size(),center-18,36./row.traces.size(),36));
                p.drawImage(QRectF(42+(36-size.width())/2.,center-size.height()/2.,size.width(),size.height()),trace.current.icon);
                p.restore();
            }
            text(p,{value_left,grouped?center-7*row.traces.size()+14*j:center-18,value_width,grouped?14.:36.},
                (grouped?trace.current.name.left(1)+" ":QString{})+uptime(trace),grouped?10:12,
                grouped?color:colors.muted,true,Qt::AlignRight|Qt::AlignVCenter);
        }
        const auto scale_color=!grouped && row.traces.front()->current.color.isValid()?colors.ink(row.traces.front()->current.color):colors.muted;
        if (!binary) text(p,{36,y+height+1,plot_left-44,13},"×"+QString::number(high,'g',3),10,scale_color,false,Qt::AlignHCenter|Qt::AlignVCenter);
        if (!observed) text(p,plot,"Waiting for readings",11,colors.subtle,false,Qt::AlignCenter);
    }
    time_axis(p,{plot_left,double(chart_bottom)-26,plot_width,26},report.window_ms,end,colors);
    qsizetype panel_index=0;
    for (const auto* section:panels.first(std::min(qsizetype(4),panels.size()))) {
        const auto area=details[panel_index++];card(p,area,colors);
        text(p,{area.left()+12,area.top()+7,area.width()-24,24},section->name,15,colors.foreground,true);
        int count=0;double y=area.top()+32;
        for(const auto& metric:section->metrics) {
            if(!visible_metric(metric))continue;
            if(count++==6)break;
            const auto color=metric.color.isValid()?colors.ink(metric.color):accent(count-1,colors);
            if(!metric.icon.isNull()) {
                const auto size=metric.icon.size().scaled(32,32,Qt::KeepAspectRatio);
                p.drawImage(QRectF(area.left()+12+(32-size.width())/2.,y+(32-size.height())/2.,size.width(),size.height()),metric.icon);
                const double x=area.left()+54,w=area.width()-66;
                const auto value=metric.icon_value.isEmpty()?metric.value:metric.icon_value;
                font(p,12);
                const double value_width=std::clamp(double(p.fontMetrics().horizontalAdvance(value)+4),75.,w*.55);
                text(p,{x,y,w-value_width-6,20},metric.label,13,colors.foreground,true);
                text(p,{x+w-value_width,y,value_width,20},value,12,colors.muted,false,Qt::AlignRight|Qt::AlignVCenter);
                bar(p,{x,y+26,w,4},metric.progress,color,colors);
                y+=40;
            } else {
                text(p,{area.left()+12,y,area.width()-24,17},metric.label,12,colors.muted);
                text(p,{area.left()+12,y+17,area.width()-24,20},metric.value,13,colors.foreground,true);
                bar(p,{area.left()+12,y+39,area.width()-24,4},metric.progress,color,colors);
                y+=48;
            }
        }
    }

    if(shown) {
        const auto area=details.back();card(p,area,colors);
        text(p,{area.left()+12,area.top()+7,area.width()-140,22},"Completed",15,colors.foreground,true);
        text(p,{area.right()-108,area.top()+9,42,20},duration(report.window_ms),11,colors.subtle,false,Qt::AlignRight|Qt::AlignVCenter);
        text(p,{area.right()-60,area.top()+9,44,20},"Session",11,colors.subtle,false,Qt::AlignRight|Qt::AlignVCenter);
        for(int i=0;i<shown;++i) {
            const auto& count=counts[i];const double y=area.top()+32+i*22;
            text(p,{area.left()+12,y,area.width()-130,20},count.label,12,colors.muted);
            text(p,{area.right()-108,y,42,20},amount(double(count.period)),13,colors.foreground,true,Qt::AlignRight|Qt::AlignVCenter);
            text(p,{area.right()-60,y,44,20},amount(double(count.session)),12,colors.subtle,false,Qt::AlignRight|Qt::AlignVCenter);
        }
    }
    if (!notes.empty()) text(p,{margin,double(bottom+3),content,20},notes.join("   ·   "),11,colors.subtle);
    return image;
}
}
