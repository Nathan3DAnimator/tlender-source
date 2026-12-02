# Tlender Mobile 0.03
@date 2026-11-04
@summary Crash reports on the phone, bug reports saved, two-finger zoom on windows and windows that fit the screen.

These are the release notes of Tlender Mobile 0.03: fixes to sending reports and to the phone's interface.

## Bug reports on the phone {#mobile-report-save}
@kind correcao
Saving or sending a bug report failed with "Could not save: could not write ./bugReport/.../report.md": the report's
folder was never created on the phone. Now it is, and the report's name carries the date and time, as on the PC.

## A report when the app crashes {#mobile-crash}
@kind novo
If Tlender Mobile crashes, it writes a report (the error, where in the code, the last actions and the log) and, on the
next launch, shows "Tlender Crashed Last Time" to send it to the developers, as on the PC. Before, the phone kept
nothing from a crash.

## Window zoom {#window-zoom}
@kind novo
Pinching two fingers over a window (Properties, Outliner, Timeline, Preferences, the report window...) shrinks or grows
its text and buttons, from 50% to 250%. The 3D viewport and the node editors keep their own zoom.

## Windows inside the screen {#mobile-windows}
@kind correcao
Windows made for a PC screen (Report a Bug, Preferences, export options...) opened wider than the phone and were cut off
at the side. Now they fit the screen.
