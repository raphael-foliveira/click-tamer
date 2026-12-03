# Click Tamer

Click Tamer is a Windows x64 VST3 clipper for kick transients and buses. Emphasis applies a high-shelf boost before clipping and its inverse after clipping. At unity output, signals below the clipping region pass through flat.

![Click Tamer 0.2.1 editor with four rotary knobs, teal readouts, and an ivory faceplate](docs/click-tamer-0.2.1.png)

- **Clip** switches between a rounded soft knee and a hard ceiling.
- **Oversampling** offers Off, 2×, and 4× with 0, 20, and 40 samples of plug-in latency respectively.
- **Threshold** sets the internal ceiling. **Shelf Frequency** aims the emphasis, and **Output** level-matches the result.

New and version 0.1.0 sessions default to Soft with 4× oversampling. For tracking, select Off with the transport stopped. For conventional broadband clipping, set Emphasis to 0 dB.

The Windows VST3 is a folder bundle. Copy the entire `ClickTamer.vst3` folder into `C:\Program Files\Common Files\VST3` and rescan the plug-ins in your DAW.

See [Building.txt](Building.txt) for the build and test commands and [Readme.txt](Readme.txt) for installation and setup.
