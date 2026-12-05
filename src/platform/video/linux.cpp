#include "writer.hpp"
#include <QProcess>
#include <QStandardPaths>
#include <stdexcept>

namespace hive::video {
namespace {
class Encoder final : public Writer {
    QProcess process_;
    QSize size_;
    int fps_;
    qint64 frame_{-1},last_time_{-1};
    QImage previous_;
    bool finished_{};
    void write(const QImage& image) {
        const auto bytes=reinterpret_cast<const char*>(image.constBits());
        if (process_.write(bytes,image.sizeInBytes())!=image.sizeInBytes()) throw std::runtime_error("Could not encode the clip");
        while (process_.bytesToWrite()>0)
            if (!process_.waitForBytesWritten(3000)) throw std::runtime_error("Clip encoding stopped responding");
    }
public:
    Encoder(const QString& file,QSize size,int fps,int bitrate):size_(size),fps_(fps) {
        const auto executable=QStandardPaths::findExecutable("ffmpeg");
        if (executable.isEmpty()) throw std::runtime_error("FFmpeg is required to record a clip");
        process_.setStandardOutputFile(QProcess::nullDevice());
        process_.setStandardErrorFile(QProcess::nullDevice());
        process_.start(executable,{"-nostdin","-hide_banner","-loglevel","error","-y","-f","rawvideo","-pix_fmt","rgba",
            "-s",QString("%1x%2").arg(size.width()).arg(size.height()),"-r",QString::number(fps),"-i","pipe:0","-an",
            "-c:v","mpeg4","-b:v",QString::number(bitrate),"-pix_fmt","yuv420p","-movflags","+faststart",file});
        if (!process_.waitForStarted(3000)) throw std::runtime_error("Could not start FFmpeg");
    }
    ~Encoder() override {
        if (process_.state()!=QProcess::NotRunning) { process_.kill(); process_.waitForFinished(1000); }
    }
    void append(const QImage& image,qint64 milliseconds) override {
        if (finished_ || image.size()!=size_ || milliseconds<=last_time_ || milliseconds<0 || milliseconds>60000)
            throw std::invalid_argument("Invalid clip frame or timestamp");
        last_time_=milliseconds;
        const auto wanted=(milliseconds*fps_+500)/1000;
        if (wanted<=frame_) return;
        const auto current=image.convertToFormat(QImage::Format_RGBA8888);
        while (++frame_<wanted) write(previous_.isNull()?current:previous_);
        write(current); previous_=current;
    }
    void finish() override {
        if (finished_ || frame_<0) throw std::logic_error("No clip to finish");
        process_.closeWriteChannel();
        if (!process_.waitForFinished(5000) || process_.exitStatus()!=QProcess::NormalExit || process_.exitCode()!=0)
            throw std::runtime_error("Could not finish encoding the clip");
        finished_=true;
    }
};
}
std::unique_ptr<Writer> writer(const QString& file,QSize size,int fps,int bitrate) {
    if (!size.isValid() || size.isEmpty() || size.width()%2 || size.height()%2 || fps<1 || fps>60 || bitrate<1)
        throw std::invalid_argument("Invalid clip dimensions or frame rate");
    return std::make_unique<Encoder>(file,size,fps,bitrate);
}
}
