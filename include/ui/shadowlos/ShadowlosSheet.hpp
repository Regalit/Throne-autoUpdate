#pragma once

#include <QString>
#include <QtCore/qnamespace.h>

class QDialog;
class QPushButton;
class QVBoxLayout;
class QWidget;

// The design library's sheet as a window of this app: a 520 px card with round corners over
// the main window, which is dimmed while the sheet is open. The consent window and the error
// popup are built on it (ShadowlosConsent.cpp, ShadowlosErrorText.cpp).
namespace Shadowlos::Sheet {

    // The window flags of a sheet: pass them to the dialog's constructor.
    Qt::WindowFlags Flags();

    // Makes [dialog] a sheet: see-through around its card, the sheet's rules set on it
    // ([extraRules] after them). Returns the card's column: 24 px margins, 16 px between its
    // parts; the card itself is the column's parentWidget().
    QVBoxLayout *Install(QDialog *dialog, const QString &extraRules = {});

    // A block button of a sheet: 56 px high, filled with the accent ([accent]) or plain. It
    // takes the keyboard focus on Tab only, so a sheet opens with no button marked.
    QPushButton *MakeButton(const QString &text, bool accent, QWidget *parent);

    // Dims [dialog]'s parent window until the dialog is gone. Nothing when there is no parent
    // window on screen.
    void Dim(QDialog *dialog);

    // Sizes [dialog] to its contents and centres it over its parent's window, kept on that
    // window's screen.
    void Place(QDialog *dialog);

    // How much taller than [height] a sheet may get on [dialog]'s screen: for a part that
    // scrolls instead of pushing the sheet off the screen.
    int RoomBelow(const QDialog *dialog, int height);

} // namespace Shadowlos::Sheet
