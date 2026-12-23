#pragma once

#include <QString>

class QWidget;

// «Отправить логи в поддержку» (Ivan, 2026-12-23): one button hands the app's logs to
// Shadowlos support on behalf of the Telegram user the app was packed for. The app sends the
// scrubbed logs with its Sl-Sub token to POST /api/mobile/support-logs; the server finds the
// user and the bot puts the file into the support chat. Without a token or a connection the
// file is saved on the Desktop for the user to attach in the support chat. Prod and dev.
namespace Shadowlos::SupportLogs {
    // The dialog (non-modal, one at a time).
    void Show(QWidget *parent);

    // The text that is sent: a header, then this run's log, the previous run's and the last
    // crashed run's, each cut to its tail, all scrubbed.
    QString Collect();

    inline constexpr auto SupportChatUrl = "https://t.me/Shadowlos_Support";
} // namespace Shadowlos::SupportLogs
