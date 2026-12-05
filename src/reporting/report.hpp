#pragma once
#include "core/runtime/statistics.hpp"
#include <QColor>
#include <QDateTime>
#include <QImage>
#include <QList>
#include <QMap>
#include <QRectF>
#include <QString>
#include <deque>
#include <optional>

namespace hive::reporting {
inline constexpr qint64 sample_interval_ms=10000;
struct Metric { QString label,value; std::optional<double> progress; QColor color; QImage icon; QString icon_value; };
struct Section { QString name; QList<Metric> metrics; QString id; std::vector<Counter> counters; };
struct Level { std::optional<double> value; double maximum{100}; };
struct Gauge { QString name; std::optional<double> percent; QString id; std::optional<double> floor; std::optional<Level> level; QImage icon; QColor color; QString chart_group; bool estimated{}; };
struct Snapshot {
    QString state,activity;
    QList<Section> sections;
    QList<Gauge> gauges;
    Gauge trend;
    std::optional<std::uint64_t> honey;
    QList<Gauge> buffs;
    std::vector<Counter> counters;
    qint64 honey_age_ms{};
    QMap<QString,std::optional<double>> buff_values;
};
struct ActivityTime { QString name; qint64 milliseconds{}; };
struct Sample { qint64 at{}; std::optional<double> percent; std::optional<double> floor; std::optional<double> level; };
struct GaugeHistory { Gauge current; QList<Sample> samples; qint64 observed_ms{},below_ms{},active_ms{},target_ms{}; std::optional<double> peak; };
struct CounterResult { QString label; std::uint64_t period{},session{}; QString summary; };
struct HoneyReport {
    std::optional<std::uint64_t> current;
    std::optional<qint64> period,session;
    std::optional<double> hourly;
    QList<Sample> rates;
    qint64 observed_ms{},baseline_delay{},current_age_ms{};
};
enum class ReportTheme { forest,midnight,graphite,black,plum,paper };
struct ReportThemeChoice { ReportTheme id; QString name; QColor swatch; };
const QList<ReportThemeChoice>& report_themes();
bool supported_report_theme(ReportTheme theme);
struct ReportAppearance {
    static constexpr int min_background_zoom=50,max_background_zoom=200;
    ReportTheme theme{ReportTheme::forest};
    int chart_height{100};
    bool activity{true},nectar{true},modules{true},totals{true};
    bool game_buff_icons{};
    QString background_image;
    int background_fade{75};
    int background_zoom{100};
    double background_x{.5},background_y{.5};
    bool operator==(const ReportAppearance&) const = default;
};
struct Report {
    Snapshot snapshot;
    QDateTime created{QDateTime::currentDateTime()};
    qint64 session_ms{},window_ms{},tracked_ms{};
    QList<ActivityTime> activities;
    QList<Sample> trend;
    int alerts{};
    HoneyReport honey;
    QList<GaugeHistory> nectar,buffs;
    QMap<QString,QList<CounterResult>> counts;
    qint64 window_age_ms{};
    ReportAppearance appearance;
    GatherTotals gathering;
};
QImage report_icon(const QString& key);
QString redact(QString text);
QString duration(qint64 milliseconds);
QString gather_run_summary(const GatherTotals& totals);
QString amount(double value);
QList<CounterResult> summarize(const Report& report,const Section& section);
QImage load_report_background(const QString& path);
QRectF report_background_crop(QSize image,QSize report,const ReportAppearance& appearance);
QImage render_report(const Report& report,const QImage* background=nullptr);
class History {
public:
    void reset(qint64 now);
    void observe(qint64 now,QString activity,bool running);
    void sample(qint64 now,const Gauge& reading);
    void sample(qint64 now,const Snapshot& snapshot);
    void alert(qint64 now);
    Report report(Snapshot snapshot,qint64 session_ms,qint64 window_ms,qint64 now) const;
private:
    struct Span { qint64 from{},to{}; QString name; };
    struct Delta { qint64 at{}; std::uint64_t value{}; };
    struct Count { Counter last; std::uint64_t session{}; std::deque<Delta> deltas; };
    struct HoneySample { qint64 at{}; std::optional<std::uint64_t> value; };
    std::deque<Span> spans_;
    std::deque<Sample> samples_;
    std::deque<qint64> alerts_;
    QMap<QString,std::deque<Sample>> traces_;
    QMap<QString,Count> counters_;
    std::deque<HoneySample> honey_;
    std::optional<HoneySample> first_honey_;
    QString trend_name_;
    qint64 began_{},last_{};
    bool running_{};
    QString activity_;
};
}
