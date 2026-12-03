# Click Tamer

Click Tamer is a Windows x64 VST3 clipper for kick transients and buses. Its two-band graph controls EQ before the clipper and automatically applies the inverse after clipping. At unity output with the cuts disabled, signals below the clipping region pass through flat.

![Click Tamer editor with two knobs, an emphasis graph, and high-pass and low-pass controls](docs/click-tamer-0.3.2.png)

- **Clip** switches between a rounded soft knee and a hard ceiling.
- **Oversampling** offers Off, 2×, and 4× with 0, 20, and 40 samples of plug-in latency respectively.
- **Threshold** sets the internal ceiling, and **Output** level-matches the result.
- **Emphasis** has two draggable bands. Each can be a low shelf, bell, or high shelf. The dashed curve shows the inverse EQ after clipping.
- **Filters** offers an input high-pass to control how much bass drives the clipper and an output low-pass to tame generated highs. The dotted trace shows the enabled cuts’ combined linear response.

New instances default to Soft with 4× oversampling and both band gains at 0 dB. For tracking, select Off with the transport stopped.

The Windows VST3 is a folder bundle. Copy the entire `ClickTamer.vst3` folder into `C:\Program Files\Common Files\VST3` and rescan the plug-ins in your DAW.

See [Building.txt](Building.txt) for the build and test commands and [Readme.txt](Readme.txt) for installation and setup.
