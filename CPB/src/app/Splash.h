// Startup splash screen: shown immediately while the main window (pages, FFmpeg, settings) is built,
// so the user never sees an unpainted / re-laying-out window at program start.
#pragma once

#include <QElapsedTimer>
#include <QSplashScreen>

#include <functional>

class Splash : public QSplashScreen {
public:
    Splash();
    // Progress 0..100 and a status line; repaints immediately.
    void step(int percent, const QString& message);
    // Shows the (fully built, hidden) main window - fading it in where the platform supports window
    // opacity - and closes the splash, after a minimum display time so the splash itself does not just
    // blink. 'onShown' runs once the window is visible (e.g. open a file given on the command line).
    void finishInto(QWidget* mainWindow, std::function<void()> onShown = {}, int minimumMs = 700);

protected:
    void drawContents(QPainter* p) override;

private:
    int m_percent = 0;
    QString m_message;
    QElapsedTimer m_clock;
};
