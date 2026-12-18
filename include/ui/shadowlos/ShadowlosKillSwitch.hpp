#pragma once

#include <QString>

#include <functional>

class QWidget;

// «Не пускать без VPN»: the kill switch. Upstream 1.4.7's guard (`ThroneCore --guard`, Windows
// WFP filters) lets out only ThroneCore, loopback, the LAN (no LAN DNS) and the throne-tun
// adapter, so when the VPN drops nothing reaches the internet with the user's own address.
//
// The guard lives as long as this app: it disarms when its stdin closes (switch off, app exit)
// or when the app itself is gone (also a crash). The filters need administrator rights, so
// turning the switch on in a non-elevated app asks to restart as administrator.
namespace Shadowlos::KillSwitch {

    enum class State {
        Off,     // the switch is off
        Arming,  // the guard is starting
        Armed,   // READY: only the VPN reaches the internet
        Failed,  // the guard refused or failed; respawned while the switch is on
        NoAdmin, // the switch is on, the app is not elevated
    };

    // Starts the guard when the switch was left on. Call once, after the main window is up.
    void Install();

    bool Enabled();
    State Current();

    // The switch. Turning it on in a non-elevated app offers the restart as administrator;
    // returns false when that was declined (the switch then stays off).
    bool SetEnabled(bool on);

    // Called on every state change (UI thread).
    void OnChanged(std::function<void()> callback);

    // App exit: close the guard's stdin and give it a moment to remove its filters.
    void Shutdown();

    // Short text for the log and the journal.
    QString StateName(State state);
}
