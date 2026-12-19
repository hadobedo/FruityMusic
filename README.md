# FruityMusic

<p align="center">
  <img src="docs/readme/banner.jpg" alt="FruityMusic: Now Playing and Library on the GTA VI phone" width="100%">
</p>

[![Ko-fi](https://img.shields.io/badge/Ko--fi-support%20me-FF5E5B?logo=ko-fi&logoColor=white)](https://ko-fi.com/nicksworks)

**The music player Rockstar should've made...** An app for [FruitBasket](https://github.com/hadobedo/FruitBasket), for GTA VI (jailbroken PS5).

- **Control the radio from the in-game phone** (along with a [home screen widget](#home-screen-widget)!)
- **Plays the radio on your TV, the DualSense speaker, or both!**
- **Connect your Jellyfin and/or Plex servers, and add local music over FTP/USB!** (more remote sources soon)
- Radio on foot without the Headphones item (with a toggle to turn the headphone muffle on or off)
- Controller delay for Bluetooth compensation etc.
- Separate volume control & output settings for on foot and in vehicles
- **Internet radio:** thousands of real stations from the Radio Browser directory, played on FruityMusic's own spot (Library > Internet radio), with favourites
- FruityMusic has its own spot on the radio wheel with your album art, song title and artist. The Vault stays separate

<a name="home-screen-widget"></a>
<p align="center">
  <img src="docs/readme/tabs.jpg" alt="The phone app playing a game station, the widget on the home screen, Up Next and Settings" width="70%">
</p>

## How to use

1. Install [FruitBasket](https://github.com/hadobedo/FruitBasket/releases/latest) 0.3.1 or newer.
2. Install FruityMusic from Get Apps in FruitBasket. Or send `install-fruitymusic.elf` from [Releases](../../releases/latest)
   to port 9021 if you'd rather keep your PS5 offline.
3. In the phone app, go to Library > Music sources > Sign in & manage. For local files, put MP3, FLAC, WAV or Ogg in
   `/data/fruitymusic/music/` or a `music/` folder on a USB drive.
4. Give FruityMusic a minute or two to appear on the wheel. On FruitBasket 0.3.1, open the in-game phone once each time you start GTA VI.
5. Tune the radio to FruityMusic, or press Play on the phone. With the radio wheel open, R2 / L2 skip and L3 shuffles.

In **Settings → HD Haptics**, use Left or Right to set how strongly the controller's haptics follow the bass and kicks. It starts off and works with both your music and GTA VI stations. Turn on **Haptics only from vehicles** to feel it only from a car's radio, like its speakers: it should be full strength in your car with the radio on and fade as you walk away from a car that's playing it. Update both the phone app and radio to use it.

With **Settings → On foot** set to Off, your music keeps playing from the car you get out of, like the game's own stations do. Walk away and it should fade out, and FruityMusic pauses once you can't hear the car any more (or it drives off, or someone changes its station). Get back in and it's still on FruityMusic.

If you’re updating from 0.2.x, update both FruityMusic and FruityMusic radio in Installed.

## Build

Needs the [PS5 payload SDK](https://github.com/ps5-payload-dev/sdk) and Python 3 (numpy, Pillow), plus nasm for FFmpeg: the first build fetches FFmpeg and builds its sound decoders for the internet radio (`tools/ffmpeg-libs.sh`).

```sh
git clone --recursive https://github.com/hadobedo/FruityMusic
make release      # release/install-fruitymusic.elf: the radio and the phone app in one installer
```

## Credits

- Based on [mastersword64](https://github.com/mastersword64)'s [GTA6-FM](https://github.com/mastersword64/GTA6-FM)
  radio research, which is also where the USB drive idea comes from
- [rigid94](https://github.com/rigid94) for internet radio and the car-radio crash fix ([#1](https://github.com/hadobedo/FruityMusic/pull/1)), and the save-load crash fix ([FruitBasket#14](https://github.com/hadobedo/FruitBasket/pull/14))
- Made by [Nick's Works](https://x.com/Nicks_Works) (me!)

Not affiliated with Jellyfin, Plex or Rockstar Games. GPL-3.0. `src/third_party/` is public domain / MIT
(stb_image, stb_vorbis, dr_mp3, dr_flac, dr_wav).

Internet radio: stations from [Radio Browser](https://www.radio-browser.info/) (not affiliated). It links
[FFmpeg](https://ffmpeg.org/) 7.1.1 (LGPL-2.1-or-later; built by `tools/ffmpeg-libs.sh`, sound decoders only) and
[BearSSL](https://bearssl.org/) (MIT, `vendor/bearssl/`). The HTTPS client in `src/inet/net/` comes from FruitChat
(rigid94, GPL-3.0).
