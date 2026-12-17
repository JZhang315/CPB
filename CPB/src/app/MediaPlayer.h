// Video playback engine on the FFmpeg libraries (libavformat demux, libavcodec decode incl. 10-bit,
// libswscale -> RGB). Runs on its own thread, paced by presentation timestamps.
#pragma once

#include <QImage>
#include <QObject>

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

struct AVFormatContext;
struct AVCodecContext;
struct AVFrame;
struct AVPacket;
struct SwsContext;

class MediaPlayer : public QObject {
    Q_OBJECT
public:
    explicit MediaPlayer(QObject* parent = nullptr);
    ~MediaPlayer() override;

    bool open(const QString& path, QString& err); // shows the first picture (paused)
    void close();
    bool isOpen() const { return m_thread.joinable(); }

    void play();
    void pause();
    void togglePlay();
    // presentation time (container seconds); keyHint = PTS of the random access picture preceding the
    // target (known from the analysis) - lets MPEG-TS / raw streams seek without trial and error
    void seek(double ptsSec, double keyHint = -1);
    void step(int frames);         // +1 next picture, -1 previous picture (pauses)
    void setSpeed(double s);
    void setLoop(bool l);
    bool playing() const { return m_playing; }
    double startTime() const { return m_start; }
    double duration() const { return m_duration; }
    double frameDuration() const { return m_frameDur; }
    void frameConsumed() { m_pendingFrames--; }
    // pictures are scaled by libswscale to fit this size (the video view), keeping the aspect ratio
    void setOutputSize(int w, int h) {
        m_outW = w;
        m_outH = h;
    }

signals:
    void frameReady(const QImage& image, double ptsSec);
    void stateChanged(bool playing);
    void reachedEnd();

private:
    void run();
    bool decodeNext(double& pts);      // next picture into m_frame
    bool seekInternal(double target, double hint); // decode up to the first picture >= target
    void emitFrame(double pts);
    bool waitUntil(double wallDue);    // false if interrupted by a command

    std::thread m_thread;
    std::mutex m_mx;
    std::condition_variable m_cv;
    bool m_quit = false;
    std::atomic<bool> m_playing{false};
    double m_speed = 1.0;
    bool m_loop = false;
    double m_seekTo = -1;
    double m_seekHint = -1;
    int m_step = 0;
    std::atomic<int> m_pendingFrames{0};
    std::atomic<int> m_outW{960}, m_outH{540};

    AVFormatContext* m_fmt = nullptr;
    AVCodecContext* m_dec = nullptr;
    AVPacket* m_pkt = nullptr;
    AVFrame* m_frame = nullptr;
    SwsContext* m_sws = nullptr;
    int m_stream = -1;
    double m_tb = 0;
    double m_start = 0, m_duration = 0, m_frameDur = 0.04;
    double m_curPts = 0;
    bool m_eofSent = false;
    bool m_needKey = true;  // drop pictures until a key picture (start / after seeks)
    bool m_havePkt = false; // m_pkt holds a packet the decoder has not accepted yet
};
