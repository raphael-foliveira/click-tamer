# Click Tamer

Click Tamer is a Windows x64 VST3 clipper for kick transients and buses. Its two-band graph controls EQ before the clipper and automatically applies the inverse after clipping. At unity output with the cuts disabled, signals below the clipping region pass through flat.

![Click Tamer editor with a clipping indicator and the expanded emphasis graph](docs/click-tamer-0.3.7.png)

- **Clip** switches between a rounded soft knee and a hard ceiling.
- **Oversampling** offers Off, 2×, and 4× with 0, 20, and 40 samples of plug-in latency respectively.
- **Threshold** sets the internal ceiling, and **Output** level-matches the result.
- The indicator below the main knobs stays dark without clipping and briefly holds the strongest color. It progresses from green to yellow at 1 dB, amber at 3 dB, and red at 6 dB of peak reduction.
- **Emphasis** has two draggable ±24 dB bands and an On/Off toggle that keeps their settings. Each band can be a low shelf, bell, or high shelf. The dashed curve shows the inverse EQ after clipping.
- **Filters** has an input high-pass knob to control how much bass drives the clipper and an output low-pass knob to tame generated highs. Turn High-pass fully down or Low-pass fully up to switch it off. The dotted trace shows the enabled cuts’ combined linear response.

New instances default to Soft with 4× oversampling and both band gains at 0 dB. For tracking, select Off with the transport stopped.

The Windows VST3 is a folder bundle. Copy the entire `ClickTamer.vst3` folder into `C:\Program Files\Common Files\VST3` and rescan the plug-ins in your DAW.

See [Building.txt](Building.txt) for the build and test commands and [Readme.txt](Readme.txt) for installation and setup.
