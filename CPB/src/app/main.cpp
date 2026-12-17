#include "MainWindow.h"
#include "Splash.h"
#include "Theme.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QFileInfo>
#include <QFont>
#include <QPalette>
#include <QTimer>

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QApplication::setApplicationName("CPBAnalyzer");
    QApplication::setOrganizationName("CPBAnalyzer");
    QApplication::setApplicationDisplayName("CPB Analyzer");
    QApplication::setApplicationVersion("1.0.0");
    QApplication::setStyle("Fusion");
    // dark base palette (set before the style sheet, which then refines every widget) before any window exists: native backgrounds are never painted white
    // (otherwise Windows shows a white frame before the style sheet paints)
    QPalette pal;
    pal.setColor(QPalette::Window, QColor(0x15, 0x17, 0x1c));
    pal.setColor(QPalette::Base, QColor(0x1b, 0x1e, 0x24));
    pal.setColor(QPalette::AlternateBase, QColor(0x20, 0x24, 0x2b));
    pal.setColor(QPalette::WindowText, QColor(0xe6, 0xe9, 0xee));
    pal.setColor(QPalette::Text, QColor(0xe6, 0xe9, 0xee));
    pal.setColor(QPalette::Button, QColor(0x23, 0x27, 0x2e));
    pal.setColor(QPalette::ButtonText, QColor(0xe6, 0xe9, 0xee));
    pal.setColor(QPalette::Highlight, QColor(0x2e, 0x47, 0x75));
    pal.setColor(QPalette::HighlightedText, Qt::white);
    pal.setColor(QPalette::ToolTipBase, QColor(0x23, 0x28, 0x30));
    pal.setColor(QPalette::ToolTipText, QColor(0xe6, 0xe9, 0xee));
    QApplication::setPalette(pal);
    app.setStyleSheet(theme::styleSheet());

    QCommandLineParser p;
    p.setApplicationDescription("H.264 / H.265 / H.266 coded picture buffer (HRD) analyzer");
    p.addHelpOption();
    p.addVersionOption();
    QCommandLineOption shot("screenshot", "Analyse the input, save a window screenshot to <png> and exit.", "png");
    QCommandLineOption page("page", "Page shown for --screenshot (0 Dashboard, 1 Source, 2 Media info, 3 Live, 4 Player, 5 CPB, 6 Bitrate, 7 Timing, 8 HRD, 9 SEI, 10 Conformance, 11 Decoder).", "index", "0");
    QCommandLineOption size("size", "Window size WxH.", "WxH");
    QCommandLineOption after("shot-after", "With --screenshot: capture after N seconds (live sources) instead of at the end.", "sec");
    p.addOption(after);
    QCommandLineOption play("play", "Start playback on the Player page after opening the input.");
    p.addOption(play);
    QCommandLineOption noDecode("no-decode", "Do not decode pictures (parse and simulate only; much faster on long inputs).");
    p.addOption(noDecode);
    QCommandLineOption soak("soak", "Diagnostics: long-run soak test. Cycles all pages, saves screenshots and logs memory / "
                                    "stream statistics to <dir> (soak.csv, pages.csv).", "dir");
    p.addOption(soak);
    p.addOption(shot);
    p.addOption(page);
    p.addOption(size);
    p.addPositionalArgument("input", "File, URL (rtp://, udp://, rtsp://, srt://) or SDP file.");
    p.process(app);

    // splash first (not for automated screenshot runs), then build the window behind it
    const bool automated = p.isSet(shot);
    Splash* splash = nullptr;
    if (!automated) {
        splash = new Splash;
        splash->show();
        splash->step(10, "Initialising…");
    }
    if (splash) splash->step(30, "Building pages and loading FFmpeg libraries…");
    MainWindow w;
    if (splash) splash->step(80, "Restoring window layout…");
    if (p.isSet(size)) {
        QStringList wh = p.value(size).split('x');
        if (wh.size() == 2) w.resize(wh[0].toInt(), wh[1].toInt());
    }
    if (p.isSet(shot) && p.isSet(after))
        w.screenshotAfter(p.value(shot), p.value(page).toInt(), int(p.value(after).toDouble() * 1000));
    else if (p.isSet(shot))
        w.setScreenshotOnFinish(p.value(shot), p.value(page).toInt());
    if (p.isSet(noDecode)) w.setDecode(false);
    if (p.isSet(soak)) w.startSoak(p.value(soak), 10);
    // input given on the command line: opened once the window is on screen
    auto openInput = [&w, &p, play]() {
        if (p.positionalArguments().isEmpty()) return;
        const QString in = p.positionalArguments().first();
        if (QFileInfo::exists(in)) w.openPath(in);
        else w.openUrl(in);
        if (p.isSet(play))
            QTimer::singleShot(qEnvironmentVariableIntValue("CPB_PLAY_DELAY_MS") > 0 ? qEnvironmentVariableIntValue("CPB_PLAY_DELAY_MS") : 1500,
                               &w, [&w]() { w.autoPlay(); });
    };
    if (splash) {
        splash->finishInto(&w, openInput);
    } else {
        w.show();
        QTimer::singleShot(0, &w, openInput);
    }
    return app.exec();
}
