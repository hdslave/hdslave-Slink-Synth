# Screen artwork, type and interfaces

The SP-16 panel uses the MIT-licensed [sixteen.screen extension header published with Anvil](https://github.com/hdslave/hdslave-Anvil-Synth/blob/main/src/sixteen_screen.h).

| Material | Origin and use |
|---|---|
| Departure Mono | Copyright 2022–2024 Helena Zhang. SIL Open Font License 1.1. The instrument uses six-pixel body advances, compact capitals and note names. [Source font](assets/fonts/DepartureMono-Regular.otf) · [Licence](licenses/OFL-departure-mono.txt) |
| Barlow SemiBold | Copyright 2017 The Barlow Project Authors. SIL Open Font License 1.1. Both MPC themes use antialiased glyphs for its labels, note names and readouts. The SP-16 panel uses antialiased glyphs at three sizes. [Font](assets/fonts/Barlow-SemiBold.ttf) · [Licence](licenses/OFL-barlow.txt) |
| Slink wordmark | Original lettering generated for this instrument with OpenAI’s image generator. The panel pairs it with the original Press Plate face. [Artwork](assets/art/slink.png) · [Panel and animation baker](tools/bake_sp16_panel.py) |
| Thorn Crown | Original chrome thorn sculpture and motion study for Slink. The desktop editor renders the shared thorn camera and step-counter artwork at four times the panel dimensions and matches the turning smiley to the shared 33 poses using the [original chrome artwork](mac-clap/tools/smiley/chrome-master.png) and [desktop smiley baker](mac-clap/tools/bake_smiley.py). Its panorama extends the original chrome whips and forked lightning with hand-drawn curves. [Shared artwork baker](tools/sp16_thorn/bake_native.py) · [Desktop header baker](mac-clap/tools/bake_header.py) · [Desktop whip composition](mac-clap/tools/footer-art/whip-panorama.js) · [Archived panel artwork and credits](mac-clap/tools/footer-art/) |
| SP-16 score lettering | Razor Choir is original Slink artwork for chrome pitch letters and cut numerals. The row legends and buttons use the panel’s swept lettering. [Pitch artwork](tools/sp16_thorn/razor-choir.js) · [Vector outlines](tools/sp16_thorn/lettering.js) |
| stb_image 2.30 | The desktop editor uses Sean Barrett’s stb_image to decode JPEG and PNG header artwork and expand zlib-compressed footer frames. MIT license. [Source and license text](mac-clap/third_party/stb/stb_image.h) |
| Barlow Condensed Bold Italic | Copyright 2017 The Barlow Project Authors. SIL Open Font License 1.1. Used for the seed digits and live value readouts. [Font](assets/fonts/BarlowCondensed-BoldItalic.ttf) · [Licence](licenses/OFL-barlow-condensed.txt) |
| Press Plate and melting smiley | Original artwork generated for this instrument with OpenAI’s built-in image generator. The approved cobalt and acid-lime composition is compiled at two display sizes. [Master](assets/explore/press-plate/master.png) · [Native pattern plate](assets/art/press-hero.png) · [Native editor plate](assets/art/press-editor.png) |
| Blacklight Transfer | The original acid-lime smiley and blue ticket art were generated for this instrument with OpenAI’s built-in image generator. The screen uses a 77 × 96 indexed sticker. [Original](assets/explore/blacklight/master.png) · [Jelly lighting](assets/explore/blacklight/jelly-finish.png) · [Native sticker](assets/art/blacklight-pass.png) |
| Earlier groove and checkerboard illustrations | Original illustrations made for this instrument with OpenAI’s built-in image generator. The earlier 320 × 50 indexed plates remain in the artwork archive. [Source artwork and prompts](assets/explore/rave/prompts.md) · [Groove plate](assets/art/groove-header.png) · [Checkerboard plate](assets/art/checker-header.png) |
| Michroma | Copyright 2011 The Michroma Project Authors. SIL Open Font License 1.1. Used in the contact sheet and earlier studies. [Font](assets/fonts/Michroma-Regular.ttf) · [Licence](licenses/OFL-michroma.txt) |
| Earlier acid screen studies | The Kernel, Ripple and Shard concepts and the striped orbit from the previous screen design are preserved in the source archive. [Concepts and prompts](assets/explore/acid/prompts.md) |
| Earlier page studies | The previous folded-ribbon mark and the Folio, Ledger and Matrix studies are retained in the source archive. [Earlier prompts](assets/explore/prompts.md) |
| Host chrome | The preview compositor uses the top 22 rows of the supplied Melodee Edit reference. The integration captures show Melodee's own Edit and Stage chrome. These files are preview fixtures. [Soft-key strip](tools/ui_preview/edit-keys.png) |

The score, articulation marks, filter plots, pickup indicators, controls and layout are drawn specifically for this instrument. The plug-in embeds native bitmaps compiled from C++ headers. The font binaries and exploration PNGs stay in the source tree. [Asset generator](tools/ui_preview/assets.py)

# The desktop VST3

The desktop VST3 holds the same instrument and editor as the desktop CLAP. Two MIT-licensed libraries, compiled from source, present it to VST3 hosts.

| Component | Origin and use |
|---|---|
| clap-wrapper 0.18.0 | Copyright 2022 defiantnerd. MIT license. Translates between the VST3 host and the CLAP instrument. Slink compiles seven of its files from copies on macOS (six patched) and eight on Windows (seven patched), and [the build file](mac-clap/cmake/SlinkVST3.cmake) lists each change. Its bundled fmt library is MIT-licensed with an exception for compiled code. Its PreSonus gain-reduction header is in the public domain. [Source](https://github.com/free-audio/clap-wrapper) · [Licence](licenses/MIT-clap-wrapper.txt) |
| VST 3 SDK 3.8.0 | Copyright 2025 Steinberg Media Technologies GmbH. MIT license. The VST3 interfaces and the SDK base classes the wrapper builds on. [Source](https://github.com/steinbergmedia/vst3sdk) · [Licence](licenses/MIT-vst3-sdk.txt) |

VST is a registered trademark of Steinberg Media Technologies GmbH.
