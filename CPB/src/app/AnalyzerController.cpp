#include "AnalyzerController.h"

#include <QElapsedTimer>
#include <QMetaObject>

#include <algorithm>
#include <cstdio>

AnalyzerController::AnalyzerController(QObject* parent) : QObject(parent) {
    qRegisterMetaType<SnapshotPtr>("SnapshotPtr");
    m_timer.setInterval(500);
    connect(&m_timer, &QTimer::timeout, this, &AnalyzerController::poll);
    m_worker = std::thread([this]() { workerLoop(); });
}

AnalyzerController::~AnalyzerController() {
    if (m_session) m_session->requestStop();
    joinThread();
    {
        std::lock_guard<std::mutex> lk(m_jobMutex);
        m_quit = true;
    }
    m_jobCv.notify_all();
    if (m_worker.joinable()) m_worker.join();
}

void AnalyzerController::joinThread() {
    if (m_thread.joinable()) m_thread.join();
}

void AnalyzerController::start(const cpb::SourceOptions& opt) {
    if (m_running) stop();
    joinThread();
    m_session = std::make_unique<cpb::AnalysisSession>();
    m_running = true;
    m_finalPending = false;
    m_live = cpb::AnalysisSession::isNetworkUrl(opt.url);
    m_lastSerial = -1;
    cpb::AnalysisSession* s = m_session.get();
    const int gen = ++m_generation;
    {
        // the first job of the new session clears the event log; drop a queued job of the old one
        std::lock_guard<std::mutex> lk(m_jobMutex);
        m_pending.reset();
    }
    m_needReset = true;
    m_thread = std::thread([this, s, opt, gen]() {
        s->run(opt);
        QMetaObject::invokeMethod(
            this, [this, gen]() { if (gen == m_generation) onThreadDone(); }, Qt::QueuedConnection);
    });
    m_timer.start();
    emit started(QString::fromStdString(opt.url));
}

void AnalyzerController::stop() {
    if (m_session) m_session->requestStop();
}

void AnalyzerController::resetCpbEvents() {
    m_cpbEvents.clear();
    m_lastFinalSerial = -1;
    m_totalUnder = m_totalOver = 0;
    m_runUnder = Run();
    m_runOver = Run();
}

void AnalyzerController::setConfig(const cpb::CpbConfig& cfg) {
    m_config = cfg;
    if (!m_current) return;
    Job j;
    j.model = m_current->model; // shares the AU chunks
    j.config = cfg;
    j.running = m_running && !m_finalPending;
    j.resetCpb = true; // a different buffer model -> recount within the current window
    j.generation = m_generation;
    submit(std::move(j));
}

void AnalyzerController::poll() {
    if (!m_session || !m_running) return;
    if (m_workerBusy) return; // previous snapshot still being analysed: skip (adapts to the input size)
    int64_t n = m_session->auSerial();
    // live sources refresh every tick (statistics depend on wall time); files only on progress
    if (n == m_lastSerial && !m_live) return;
    m_lastSerial = n;
    QElapsedTimer t;
    t.start();
    Job j;
    j.model = m_session->snapshot();
    if (qEnvironmentVariableIsSet("CPB_PROFILE"))
        std::fprintf(stderr, "[profile] snapshot copy %lld ms, AUs %lld\n", t.elapsed(), (long long)n);
    j.config = m_config;
    j.running = true;
    j.generation = m_generation;
    submit(std::move(j));
}

void AnalyzerController::onThreadDone() {
    m_timer.stop();
    joinThread();
    Job j;
    j.model = m_session->snapshot();
    j.config = m_config;
    j.running = false;
    j.final = true;
    j.generation = m_generation;
    m_finalPending = true;
    submit(std::move(j));
}

void AnalyzerController::submit(Job&& job) {
    if (m_needReset) {
        job.resetAll = true;
        m_needReset = false;
    }
    {
        std::lock_guard<std::mutex> lk(m_jobMutex);
        if (m_pending && m_pending->generation == job.generation) {
            // replaced before it started: keep its one-shot flags
            job.resetAll |= m_pending->resetAll;
            job.resetCpb |= m_pending->resetCpb;
            job.final |= m_pending->final;
        }
        m_pending = std::move(job);
        m_workerBusy = true;
    }
    m_jobCv.notify_one();
}

void AnalyzerController::workerLoop() {
    for (;;) {
        Job job;
        {
            std::unique_lock<std::mutex> lk(m_jobMutex);
            m_jobCv.wait(lk, [this]() { return m_quit || m_pending.has_value(); });
            if (m_quit) return;
            job = std::move(*m_pending);
            m_pending.reset();
        }
        QElapsedTimer t;
        t.start();
        SnapshotPtr snap = analyse(job);
        if (qEnvironmentVariableIsSet("CPB_PROFILE"))
            std::fprintf(stderr, "[profile]   analysis %lld ms (worker)\n", t.elapsed());
        const bool final = job.final;
        const int gen = job.generation;
        QMetaObject::invokeMethod(
            this, [this, snap, final, gen]() { deliver(snap, final, gen); }, Qt::QueuedConnection);
    }
}

SnapshotPtr AnalyzerController::analyse(Job& job) {
    if (job.resetAll) {
        m_streamEvents.clear();
        m_lastModelEventId = -1;
        resetCpbEvents();
    } else if (job.resetCpb) {
        resetCpbEvents();
    }
    auto snap = std::make_shared<AnalysisSnapshot>();
    snap->model = std::move(job.model);
    snap->config = job.config;
    snap->running = job.running;
    if (!snap->model.aus.empty()) {
        snap->cpb = cpb::simulateCpb(snap->model, job.config);
        snap->stats = cpb::computeBitrateStats(snap->model, snap->cpb);
        snap->checks = cpb::runConformance(snap->model, snap->cpb, snap->stats);
        snap->live = cpb::computeLiveStats(snap->model, snap->cpb);
    }
    collectEvents(*snap);
    return snap;
}

void AnalyzerController::deliver(SnapshotPtr snap, bool final, int generation) {
    {
        std::lock_guard<std::mutex> lk(m_jobMutex);
        if (!m_pending) m_workerBusy = false;
    }
    if (generation != m_generation) return; // result of a previous session
    m_current = snap;
    QElapsedTimer pt;
    pt.start();
    emit updated(m_current);
    if (qEnvironmentVariableIsSet("CPB_PROFILE")) std::fprintf(stderr, "[profile]   pages %lld ms\n", pt.elapsed());
    if (final) {
        m_finalPending = false;
        m_running = false;
        const auto& m = snap->model;
        if (m.aus.empty() && !m.error.empty()) emit failed(QString::fromStdString(m.error));
        emit finished(m_current);
    }
}

static std::string fmtMs(double s) {
    char b[32];
    std::snprintf(b, sizeof b, "%.1f ms", s * 1000);
    return b;
}

void AnalyzerController::collectEvents(AnalysisSnapshot& s) {
    const auto& m = s.model;
    // 1) stream / network events from the session
    for (const auto& e : m.events)
        if (e.id > m_lastModelEventId) {
            m_streamEvents.push_back(e);
            m_lastModelEventId = e.id;
        }
    while (m_streamEvents.size() > 3000) m_streamEvents.pop_front();

    // 2) CPB events for AUs whose result is final (removal time covered by received data)
    const auto& au = s.cpb.au;
    const int N = int(m.aus.size());
    double covered = 1e300;
    if (s.running) {
        covered = -1;
        for (int i = N - 1; i >= 0; --i)
            if (au[size_t(i)].valid) {
                covered = au[size_t(i)].taf;
                break;
            }
    }
    auto report = [&](Run& run, int64_t serial, double when, double amount, bool under) {
        if (under) ++m_totalUnder; else ++m_totalOver;
        bool extend = run.eventId >= 0 && serial - run.last <= 3;
        if (extend) {
            run.last = serial;
            run.count++;
            run.worst = std::max(run.worst, amount);
            for (auto it = m_cpbEvents.rbegin(); it != m_cpbEvents.rend(); ++it)
                if (it->id == run.eventId) {
                    it->text = std::string(under ? "CPB underflow" : "CPB overflow") + " x" + std::to_string(run.count) +
                               " (AU #" + std::to_string(run.first) + " - #" + std::to_string(run.last) + "), worst " +
                               (under ? "late by " + fmtMs(run.worst) : "+" + std::to_string(int64_t(run.worst / 1000)) + " kbit");
                    break;
                }
            return;
        }
        cpb::StreamEvent e;
        e.id = m_nextCpbEventId++;
        e.wall = when;
        e.au = serial;
        e.severity = 2;
        e.text = std::string(under ? "CPB underflow at AU #" : "CPB overflow at AU #") + std::to_string(serial) + ", " +
                 (under ? "late by " + fmtMs(amount) : "+" + std::to_string(int64_t(amount / 1000)) + " kbit above CPB size");
        m_cpbEvents.push_back(e);
        run = Run{serial, serial, e.id, 1, amount};
    };
    for (int i = 0; i < N; ++i) {
        const auto& t = au[size_t(i)];
        const auto& a = m.aus[size_t(i)];
        if (!t.valid || a.index <= m_lastFinalSerial) continue;
        if (t.tr > covered) break;
        double when = m.live && a.recvEnd >= 0 ? a.recvEnd : a.dtsSec;
        if (t.uncertain) {
            m_lastFinalSerial = a.index;
            continue;
        }
        if (t.underflow) report(m_runUnder, a.index, when, t.taf - t.trn, true);
        if (t.overflow) report(m_runOver, a.index, when, t.fullBefore - s.cpb.cpbSize, false);
        m_lastFinalSerial = a.index;
    }
    while (m_cpbEvents.size() > 3000) m_cpbEvents.pop_front();

    s.events.clear();
    s.events.reserve(m_streamEvents.size() + m_cpbEvents.size());
    std::merge(m_streamEvents.begin(), m_streamEvents.end(), m_cpbEvents.begin(), m_cpbEvents.end(),
               std::back_inserter(s.events), [](const cpb::StreamEvent& x, const cpb::StreamEvent& y) { return x.wall < y.wall; });
    s.totalUnderflows = m_totalUnder;
    s.totalOverflows = m_totalOver;
}

