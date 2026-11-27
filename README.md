# NetRadio

A small JUCE plugin (VST3 + LV2 + standalone) that plays an internet radio
stream. Paste a stream URL, press Play, and the decoded audio comes out of the
plugin's stereo output. Decoding is done by `ffmpeg`, which the plugin starts as
a child process.

## Install build dependencies (Ubuntu / Ubuntu Studio)

    sudo apt install build-essential cmake git ffmpeg \
      libasound2-dev libjack-jackd2-dev libfreetype-dev libfontconfig1-dev \
      libx11-dev libxcomposite-dev libxcursor-dev libxext-dev libxinerama-dev \
      libxrandr-dev libxrender-dev libglu1-mesa-dev mesa-common-dev

## Build

    cmake -B build -DCMAKE_BUILD_TYPE=Release
    cmake --build build -j$(nproc)

The first configure downloads JUCE (a few minutes). After the build the plugins
are copied to `~/.vst3/NetRadio.vst3` and `~/.lv2/NetRadio.lv2`. A standalone
app is in `build/NetRadio_artefacts/Release/Standalone/`.

## Use

1. Load NetRadio on an instrument/generator track in Ardour (rescan plugins if needed).
2. Paste a direct stream URL (e.g. one ending in .mp3, .aac or /stream) and press Play.
   Playlist files (.m3u, .pls) are not supported; open them in a text editor to
   find the real stream URL.
3. If Ctrl+V does not work inside the plugin window, use the Paste button.

The URL and play state are saved with the session.

## Notes

- Only http:// and https:// URLs are accepted.
- The plugin buffers about 1 second before it starts playing, with room for 6 seconds.
  If the stream's clock and your audio interface drift apart, you may hear an
  occasional re-buffer on very long sessions.
