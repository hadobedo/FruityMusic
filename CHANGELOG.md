# Changelog

## 0.3.0

- **FruityMusic now has its own spot on the radio wheel!** It no longer takes over The Vault. Open the in-game phone once after starting GTA VI and give it about a minute
- Other stations keep their song titles and artists when you switch away from FruityMusic
- Your music should pick up where you left off after an update or a game restart
- MP3s without a length tag now show their duration

## 0.2.8

- The Radio tab now shows the song and artist under the station you’re listening to
- Fixed Now Playing and the home screen widget showing your paused music instead of the in-game radio when switching stations. For the widget artwork fix, update [FruitBasket](https://github.com/hadobedo/FruitBasket/releases/tag/v0.3.1) to 0.3.1

## 0.2.7

- Now Playing and the home screen card show the game station's picture while you're tuned to one, even with the radio wheel open, and the right one when you switch stations. Album art shows only on FruityMusic

## 0.2.6

- **Now Playing and the home screen card show the song's album art again!** They used to show The Vault's picture no matter what played. Songs without art show the plain radio picture

## 0.2.5

- Should get along better with other mods that change the same part of the game as the radio. Works best with [FruitBasket 0.2.9](https://github.com/hadobedo/FruitBasket/releases/tag/v0.2.9)

## 0.2.4

- **The TV and controller volume and the controller delay moved to FruitBasket's App audio page!** One place for FruityMusic and every app with sound. Needs FruitBasket 0.2.8
- Your music keeps playing when apps like Gully Bird play sounds

## 0.2.3

- Works with FruitBasket 0.2.3, which fixes saves failing to load. Update FruitBasket too: the station icons need it

## 0.2.2

- **Dialogue, gunshots and other game sounds no longer get muffled while the radio plays on foot!** Toggle "Headphones muffle the game" in Settings if you want that effect back.
- Fixed DJ talk and song starts meant for the DualSense sometimes playing on the TV, and the DualSense's sound crackling or drifting out of sync after a long time on the radio.
- Opening Settings on a game station no longer switches to the previous station.
- After the radio updates while you play, your music should keep going from the same spot instead of coming back paused.
- Your music on foot and on the DualSense should now dip when the game turns its radio down for a moment, like the game's own stations do.

## 0.2.1

- **The radio can now update while you play!** Needs [FruitBasket 0.2.1](https://github.com/hadobedo/FruitBasket/releases/tag/v0.2.1).
- Game stations play on the controller on foot again (they stayed silent while your own music was paused).
- On a game station, Prev / Next show plain arrows, since they change the station rather than skip a song.
- Installing offline is now one file: send `install-fruitymusic.elf` from [Releases](https://github.com/hadobedo/FruityMusic/releases/latest). Install [FruitBasket](https://github.com/hadobedo/FruitBasket) first.

## 0.2

- **Renamed to FruityMusic.** (your settings carry over)
- **Plex and local files**, next to Jellyfin. Local files: MP3, FLAC, WAV or Ogg on the console or a USB drive (the USB idea comes from [mastersword64](https://github.com/mastersword64)'s [GTA6-FM](https://github.com/mastersword64/GTA6-FM)). Sign in from the phone app: Library > Music sources.
- **Controller speaker.** On foot, play through the TV, the controller or both. In a vehicle, the controller can play along with the car radio, or on its own with the TV muted (DJ included). Adjustable controller delay for Bluetooth audio.
- **Change game stations from the phone.** Use the Radio tab, or Prev / Next while a game station plays. Game stations get Stop instead of Pause, and keep their name and art while stopped.
- **New phone app.** Now Playing, Library (artists, albums, songs), Up Next, Radio, Settings, light mode and a home screen widget. Needs FruitBasket 0.2.0.
- **Radio on foot**, without headphones. With headphones, the game's own radio wheel changes station.
- **Volume.** Separate TV and Controller levels in Settings. Optional separate on-foot and vehicle volume. The controller level takes effect after you restart the game once.
- **Even loudness.** Your music plays at the same level as the game's stations, so it no longer drowns out gunshots and dialogue.
- Getting in and out of vehicles no longer stutters, plays the wrong station or plays two radios at once.
- Starts paused. It plays when you tune to FruityMusic or press Play.
- Pause on foot also turns the radio off.
- Works alongside other game mods without clashing.
- Fixes: the station name no longer shows as the artist; Play and Pause no longer overlap.

## 0.1

- First release: your Jellyfin music as its own station on the GTA VI radio wheel, with album art, plus a FruitBasket phone app.
