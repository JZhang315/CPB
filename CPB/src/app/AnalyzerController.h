#pragma once

#include "Analysis.h"
#include "Session.h"

#include <QObject>
#include <QTimer>

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <deque>
#include <memory>
#include <thread>

struct AnalysisSnapshot {
    cpb::StreamModel model;
    cpb::CpbConfig config;
    cpb::CpbResult cpb;
    cpb::BitrateStats stats;
    std::vector<cpb::ConformanceCheck> checks;
    cpb::LiveStats live;
    std::vector<cpb::StreamEvent> events; // stream + CPB events, chronological (bounded)
    int totalUnderflows = 0;              // cumulative since start (also AUs that left the live window)
    int totalOverflows = 0;
    bool running = false;
};
using SnapshotPtr = std::shared_ptr<const AnalysisSnapshot>;
Q_DECLARE_METATYPE(SnapshotPtr)

class AnalyzerController : public QObject {
    Q_OBJECT
public:
    explicit AnalyzerController(QObject* parent = nullptr);
    ~AnalyzerController() override;

    void start(const cpb::SourceOptions& opt);
    void stop();
    bool running() const { return m_running; }
    void setConfig(const cpb::CpbConfig& cfg);
    const cpb::CpbConfig& config() const { return m_config; }
    SnapshotPtr current() const { return m_current; }
    uint64_t bytesRead() const { return m_session ? m_session->bytesRead() : 0; }
    cpb::AnalysisSession::Progress progress() const { return m_session ? m_session->progress() : cpb::AnalysisSession::Progress{}; }

signals:
    void started(const QString& source);
    void updated(SnapshotPtr snap);
    void finished(SnapshotPtr snap);
    void failed(const QString& message);

private slots:
    void poll();
    void onThreadDone();

private:
    // Analysis of a model snapshot (CPB simulation, statistics, conformance, events) runs on a worker
    // thread; the GUI thread only takes the (cheap, chunk-sharing) model snapshot and draws the result.
    struct Job {
        cpb::StreamModel model;
        cpb::CpbConfig config;
        bool running = false;
        bool final = false;      // last snapshot of a session: emits finished()
        bool resetAll = false;   // new session: clear the event log
        bool resetCpb = false;   // buffer model changed: recount CPB events
        int generation = 0;
    };
    void submit(Job&& job);
    void workerLoop();
    void deliver(SnapshotPtr snap, bool final, int generation);
    SnapshotPtr analyse(Job& job); // worker thread
    void collectEvents(AnalysisSnapshot& s); // worker thread
    void resetCpbEvents();                   // worker thread
    void joinThread();

    std::unique_ptr<cpb::AnalysisSession> m_session;
    std::thread m_thread;
    QTimer m_timer;
    std::atomic<bool> m_running{false};
    cpb::CpbConfig m_config;
    SnapshotPtr m_current;
    bool m_finalPending = false;
    bool m_needReset = false;     // next job starts a new event log // session ended, final analysis queued / running

    // worker
    std::thread m_worker;
    std::mutex m_jobMutex;
    std::condition_variable m_jobCv;
    std::optional<Job> m_pending; // latest job wins (flags of replaced jobs are merged)
    bool m_workerBusy = false;    // a job is queued or being analysed (GUI thread view)
    bool m_quit = false;
    int64_t m_lastSerial = -1;
    bool m_live = false;
    int m_generation = 0;

    // cumulative event log (worker thread only)
    std::deque<cpb::StreamEvent> m_streamEvents;
    std::deque<cpb::StreamEvent> m_cpbEvents;
    int m_lastModelEventId = -1;
    int64_t m_lastFinalSerial = -1;
    int m_totalUnder = 0, m_totalOver = 0;
    int m_nextCpbEventId = 1000000000;
    struct Run { int64_t first = -1, last = -1; int eventId = -1; int count = 0; double worst = 0; };
    Run m_runUnder, m_runOver;
};
