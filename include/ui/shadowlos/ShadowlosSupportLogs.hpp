#pragma once

#include <QString>

#include <functional>

class QWidget;

// «Отправить логи в поддержку» (Ivan, 2026-12-23): one button hands the app's logs to
// Shadowlos support on behalf of the Telegram user the app was packed for. The app sends the
// scrubbed logs with its Sl-Sub token to POST /api/mobile/support-logs; the server finds the
// user, keeps the log and the bot puts a copy into the support chat. Prod and dev.
// Ivan 2026-12-23 (mockup-logs-v2.png): no dialog; the press sends at once and a small
// popup says whether it went. Nothing for the person to do after: a log that did not go
// out is kept and sent again by itself.
namespace Shadowlos::SupportLogs {
    // Sends now; the result popup goes over [anchor] (the logs view) when it is on screen,
    // else over [window]'s corner. [done] runs when the send is over. One at a time.
    void Send(QWidget *window, QWidget *anchor, std::function<void()> done = {});
    bool Busy();

    // The retry of a log that could not go out (every 5 min and a minute after start).
    void Install(QWidget *window);

    // The text that is sent: a header, then this run's log, the previous run's and the last
    // crashed run's, each cut to its tail, all scrubbed.
    QString Collect();

    inline constexpr auto SupportChatUrl = "https://t.me/Shadowlos_Support";
} // namespace Shadowlos::SupportLogs
