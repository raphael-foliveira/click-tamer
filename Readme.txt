Click Tamer 0.2.1
Windows x64 VST3 audio effect

INSTALL

Extract the ZIP. Copy the entire "ClickTamer.vst3" folder into
C:\Program Files\Common Files\VST3 and rescan plug-ins in your DAW.
The system folder may require administrator approval. If your DAW scans
per-user VST3 plug-ins, you can use %LOCALAPPDATA%\Programs\Common\VST3.

Insert Click Tamer on a kick track or kick-only bus so you can shape the
attack independently of the rest of the kit. If your drum instrument uses
multiple outputs, route the kick to a dedicated return in your DAW and
insert Click Tamer there.

FIRST PASS

1. Loop a few hits, including quieter and louder velocities.
2. Start at +6 dB Emphasis and 3.50 kHz.
3. Lower Threshold from 0 dBFS until the sharp edge backs off. If the low
   end starts losing weight, raise Threshold and try a little more Emphasis.
4. Sweep Shelf Frequency to find which part of the attack needs softening.
5. Level-match with Output and compare using Bypass.

CONTROLS

Emphasis        0 to +18 dB. Boost before clipping and its inverse after.
Threshold      -36 to 0 dBFS. Internal clip ceiling. The soft knee begins
                about 2.5 dB below it. The filters and Output can change
                the final peak level.
Shelf frequency 1 to 12 kHz. Midpoint of the broad shelf transition.
Output         -12 to +12 dB. Level trim after processing.
Bypass          Switches to the latency-matched unprocessed signal.
Clip mode       Soft rounds into the ceiling. Hard clamps at the ceiling.
                Set Emphasis to 0 dB for conventional broadband clipping.
Oversampling    Off (0 samples), 2x (20 samples), or 4x (40 samples).
                Use Off for tracking and switch modes with playback
                stopped so the host can update delay compensation.

Drag knobs vertically. Shift slows dragging or scrolling. Double-click
a knob to reset it. Arrow keys adjust the selected control.

Click Tamer supports mono and stereo. Sessions saved with version 0.1.0
open in Soft mode with 4x oversampling. The signal stays flat at unity
output below the clip knee or threshold, apart from any oversampling delay.
Clipping creates harmonics, so heavier settings can change the kick body too.
