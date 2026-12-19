# Control protocol

The interface the FruityMusic phone app (`phone/app.c`, slug `fruityfish`) uses. FruityMusic keeps it byte for byte
compatible with the GTA6-FM-jellyfin radio it replaces.

## Transport

- **Control:** UDP, bound to `0.0.0.0:9112`. If 9112 is taken, `9122` is used instead (the phone app does not know
  about the fallback). the phone app sends to `127.0.0.1:9112`.
- One command per datagram, no terminator needed (trailing `\r` / `\n` are stripped). Max 127 bytes, except `login` below.
- Commands are matched by **prefix** (`next`, `nextxyz` and `next 3` are all `next`).
- Queries are answered with one datagram to the sender's address and port. Other commands get no reply.
- **File fallback:** `/data/fruitymusic/cmd.txt`, checked every 0.5 s. Its first line is run as one command, then the
  file is deleted. Queries in it get no reply.
- **Single instance:** UDP `127.0.0.1:9118`. A copy that can't bind it posts a notification and exits.

## Queries (reply sent)

| Command | Reply |
|---|---|
| `np` | `<elapsed s> <length s> <playing\|paused> <cur>/<n> vol <v> sh <0\|1> q <queued> <artist - title>` |
| `status` | `<playing\|paused> <cur>/<n> vol <v> mode <car\|always> <artist - title>` |
| `upnext <off> <n>` | `<total>` then, per entry, `\n<q\|o><index> <secs>\t<artist - title>` (`<secs>`: the length, 0 = unknown) |
| `lib <off> <n>` | `<total>` then, per track, `\no<index> <secs>\t<artist - title>` |
| `jf` | `ok <username>@<server>` or `error <reason>` for the latest Jellyfin load or sign-in attempt |
| `src` | one line per source: `<id>\t<on 0/1>\t<tracks, -1 = not loaded>\t<status>`; ids `jellyfin`, `plex`, `local` |
| `srcon <id>` / `srcoff <id>` | `ok` or `err source`: turn a source on or off in `sources=` (send `reload` to apply) |
| `srcctl plex pin` | `code <XXXX>` to enter at plex.tv/link, or `err <reason>` |
| `srcctl plex poll` | `wait`, `ok <server name>` (the library reloads) or `err <reason>`. Poll every 2â€“3 s after `pin` |
| `albums <off> <n> [<artist>]` | `<total>`, then `a<album>\t<name>\t<artist Â· n tracks>` lines (all albums by name, or one artist's) |
| `artists <off> <n>` | `<total>`, then `r<artist>\t<name>\t<n albums Â· n tracks>` lines |
| `album <album> <off> <n>` | `<total>`, then `t<k> <track> <secs>\t<title>\t<no Â· artist>` lines (k: its place in the album) |
| `srcctl plex forget` | `ok`: drops the Plex server and token (the library reloads) |
| `haptics`, `haptics on`, `haptics off`, `haptics <1..100>` | HD Haptics (the controller's haptics follow the music, for both library and game radio): show stats, enable, disable or set the strength. A strength enables it. `haptics lead <car ms> <foot ms>`, `haptics sync <ms>` (> 0: the controller later), `haptics port` (the game's haptics port now), `haptics vehicle on\|off` (vehicle only: the haptics come only from vehicles' radios, full in your vehicle with its radio on, fading with distance on foot near one, off otherwise; off by default). `rumble ...` is the same command (the old name) |
| `spk` | `foot <0\|1> out <tv\|pad\|both> padcar <0\|1\|2> vol <0..100> sync <ms> svc <0\|1> carlead <ms> pocket <0\|1> mode <0\|1\|2> radio <-1\|0\|1> veh <0\|1> media <-1..10> split <0\|1> mf <n> mc <n> overall <-1..10> pad <0..10> psvc <0\|1> muffle <0\|1> car <0\|1> live <0\|1> bass <0..100> hveh <0\|1>`: speaker settings; mode 0 game radio only, 1 on foot, 2 the car's copy to the controller. `media` / `overall`: the game's levels (-1 unknown); `mf` / `mc`: the on-foot / vehicle levels; `pad`: the controller level; `psvc` 1: the service can set it (v7); `bass`: HD Haptics' strength (0 off), `hveh`: its vehicle only |
| `gs` | the game station playing: `<elapsed ms> <length ms> <station>\t<title>\t<artist>`, `S <station>` (stopped with `radiostop`), or `-` |
| `diag` | free-form multi-line text for people (not parsed by the phone app) |

- `np`: elapsed and length are `-1` when the length is unknown. `cur` is 1-based (0 with an empty library).
  The phone app parses it with `"%d %d %15s %d/%d vol %d sh %d q %d %n"` and takes the rest as the title. It falls back to
  `status` if `np` fails.
- `upnext`: the queue first (`q<j>`, j = queue position, for `playq`), then the play order after the current
  track (`o<i>`, i = track index, for `play`). `total` = queue length + (n - 1).
- `lib`: every track in library order (`o<i>`).
- `n` is capped at 12. Each title is cut to 63 bytes (possibly mid UTF-8 sequence, as before). A reply is at
  most 1,399 bytes.
- Tabs and newlines in titles are replaced by spaces. The title is `Artist - Title`, or just `Name` when the
  item has no artist. The phone app splits on the first ` - `.

## Commands (no reply)

| Command | Effect |
|---|---|
| `next` / `prev` | skip. `prev` steps back in the play order (from a queued track: back to the order's track) |
| `play <i>` | play track i now; the order continues from it |
| `playq <j>` | play queue entry j now; entries before it are dropped |
| `enqueue <i>` | add track i to the queue (max 64), with a notification |
| `shuffle` | toggle shuffle, reshuffle (the playing track stays), save `shuffle=` to radio.txt |
| `pause` / `resume` | pause: our queue is held and the on-foot radio goes off. On a game station they act as `radiostop` / `radioplay`. The radio starts paused and plays when the game's radio is tuned to our station |
| `live on\|off` / `live reset` | live radio (saved as `live=`): the station is always on air, see below. `reset`: its clock back to everyone's (undoes the shift skips made) |
| `radiostop` / `radioplay` | turn the game station off (on foot or the vehicle's) / on again |
| `overall <0..10>` | the game's Overall level (the TV) |
| `padvol <0..10>` | the controller's own level (speaker service v7, loaded with no game running) |
| `split on\|off` / `mediafoot <0..10>` / `mediacar <0..10>` | separate on-foot / vehicle levels of the game's Media |
| `autolevel on\|off` / `ourgain <dB>` | level our music to the game stations' loudness (default on) / a fixed trim |
| `vol<N>` / `vol <N>` | stores N (the phone app sends 0..200 in steps of 10). Reported in `np` / `status`; **no audible effect**: the game's radio volume applies (same as the old radio in radio-output mode) |
| `mode car\|always` | stored and reported; no effect |
| `reload` | fetch the library again; the playing track and the queue are kept (matched by item id, else by source, title, artist, album and length: a file added to the server again gets a new id) |
| `login <url>\t<username>\t<password>` | sign in, save the token, and replace the library and queue on success |
| `playalbum <album> <k>` | play the album's track k; the rest of the album replaces the queue |
| `enqueuealbum <album>` | add the whole album to the queue |
| `login plex <url>\t<token>` | use a Plex server by address and `X-Plex-Token` (saved to `plex.txt`) |
| `foot [on\|off]` / `pocket [on\|off]` | play on foot (one setting: `pocket` = `foot`); no argument toggles |
| `footout tv\|pad\|both` | on foot: the TV, the controller speaker or both |
| `footvol <0..100>` | on-foot volume |
| `padcar off\|on\|only` | in a car: the TV, TV + controller, controller only (the TV muted) |
| `sync <ms>` / `carlead <ms>` / `ourlead <ms>` | controller delay against the TV (-500..500) |
| `stop` | stop and exit (also accepted while waiting for the game, so a new copy can take over) |

Diagnostics (no reply, results in `radio.log` or files): `voices <s>` every stream player that plays for s seconds;
`streams` the radio's streams; `trackinfo` the tuned station's tracks; `peek <hex addr> <n>` n qwords of game memory;
`capture` 20 s of the car copy to `carcopy.wav`; `pcap` 10 s of the controller mix, `pc_master.wav` / `pc_mix.wav`.

Unknown commands are ignored.

**Picked tracks** (`play`, `playq`, `playalbum`, and the queue's next on `next` or when a song ends) are opened before
the song playing stops. One that won't open never turns into another song without a word: a notification says
`Couldn't play <title>` (`Couldn't play <title> or the next <n> songs` for a run), then the album's / queue's next
plays (at most 5 tried in a row), else the song playing goes on (nothing playing: the live radio or the play order).
On an HTTP 404 (Jellyfin or Plex: the id is gone, usually because the file was added again) the library is loaded
again in the background first, at most once a minute, and the same song is looked for by title, artist, album and
length and tried once more. Track, album and artist numbers the phone got before a reload still mean the same song /
album / artist until it lists that kind again (`lib` / `upnext`, `albums`, `artists`).

Send `login` from `127.0.0.1` with literal tabs between fields. URL, username and password may be up to 255, 127
and 511 UTF-8 bytes respectively. Use `jf` to check the result after the server and library have responded. The
command is accepted over UDP only.

## Files (`/data/fruitymusic/`)

| File | |
|---|---|
| `jellyfin.txt` | `url=`, `username=` and `password=` for initial sign-in. FruityMusic saves `token=` and removes `password=` after authentication. API key setup still uses `api_key=` and optional `user=`. Library filters are `playlist=`, `parent_id=`, `genre=` and `limit=`. |
| `plex.txt` | `url=`, `token=`, `client=` (this console's Plex client id), `server=`, `section=` (one library by name or key), `limit=` |
| `music/` | local files (MP3, FLAC, WAV, Ogg), any depth. Also read: `/mnt/usb0..7/music/`, `/mnt/usb0..7/radio/`, `/data/gta6-fm/` (top folder only) |
| `radio.txt` | `sources=` (enabled sources in library order, default `jellyfin,plex,local`), `shuffle=`, `track_notify=`, `station=vault\|tuned`, `split_volume=`, `media_foot=`, `media_car=`, `pad_volume=`, `haptics=` (off by default), `haptics_strength=`, `haptics_lead_ms=`, `haptics_sync_ms=`, `haptics_vehicle=` (0 by default), `auto_level=`, `our_gain_db=` (template written if missing; old keys tolerated) |
| `resume.txt` | `<pid> <time> <playing 0\|1> <seconds>` then the track's key: where the song was, written every 5 s while it changes and at stop. The next start goes on from there (any game); it also plays at once if it was playing in the same game less than 2 minutes ago (an update). Not used with live radio |
| `live.txt` | live radio: the clock shift (ms), then the song it last started: when its slot began (ms since 2026-01-01 UTC, not shifted) and its key. At start and when the library or shuffle changes, the clock is moved so that song keeps its slot |
| `radio.log` | log, truncated at start. Jellyfin credentials are omitted |
| `nowplaying.txt` | the current `artist - title`, cut to 30 bytes |
| `internet.txt` | internet radio: `fav` and `last` lines, tab-separated: uuid, name, address, country, codec, kbit/s, HLS 0/1, logo address |
| `cmd.txt` | command file fallback (see above) |
| sources page | `http://127.0.0.1:9114/` (loopback only): a card per source. `GET /src` = the `src` reply; `POST /toggle` (`id=`, `on=`); `POST /login` (Jellyfin `url=`, `user=`, `pass=`); `POST /plex/login` (`url=`, `token=`); `POST /plex/pin\|poll\|forget` = the `srcctl plex` replies; `POST /rescan`; `GET /status` = `wait` or the last sign-in's result. Opened in the PS5 browser by the phone app |

## Live radio (`live=1`)

The station is always on air, like the game's own. The schedule is rounds of the whole library back to back from
2026-01-01 00:00 UTC; each round in its own order (shuffle on: a hash of each track's source and key with the round
number, so it doesn't depend on the order a server lists tracks in; shuffle off: library order). Each track lasts what
the library says (Jellyfin `RunTimeTicks`, Plex `duration`, local files from their headers; unknown: 4 minutes).
Tuning to the station, Play, getting heard again (another station, radio off) and every start work out the song on
now and join it part-way through. While you listen, songs are never cut: when one ends, or on R2 / L2, the next /
previous one starts from the top and the clock shift (`live.txt`) moves by the difference, so the station goes on from
what you heard. A picked track or the queue plays in between; then the station goes on with what's on air then, from
the top. Tracks added or removed (or a server not reached at start) change the round's length and order: the clock is moved so
the song last started keeps its place, and the station goes on from there.

Set `headphone_muffle=1` in `radio.txt` to keep the game's muffling while your music plays with in-game headphones equipped. The default is `0`.

FruitBasket installs the ELF itself as `/data/fruitbasket/apps/fruityfish_radio/app.elf` (slug `fruityfish_radio`, kept from 0.1 so installs update in place, started once
per game process). FruityMusic does not write to that folder.

## Internet radio (`inet`)

Stations from the [Radio Browser](https://www.radio-browser.info/) directory (free, no key) play on FruityMusic's own
station in place of the library. They never enter the library, Up Next, shuffle or live radio. Next / Previous step
through the favourites (with none, the station plays on). Picking a song, an album or an Up Next entry ends the
station; so does `inet stop`, and the music goes on where its order was. A station that drops plays silence and
reconnects (1, 2, 5, 10, 30 s apart); it never starts a song of the library in its place. Not heard for 30 s (paused,
another station), it is opened again when heard, to join it live.

All replied to:

| Command | Reply |
|---|---|
| `inet find <what>` | `ok` / `err`. Looks it up in the background: `fav`, `pop`, `genres`, `countries` (by stations, the United States first), `tag <genre>`, `cc <country code>`, `name <text>`. `genres` and `countries` fill list 0, the rest list 1 |
| `inet list <0\|1> <off> <n>` | `<ready\|loading\|error> <total>\t<heading or the reason>`, then up to 12 rows `<line 1>\t<line 2>\t<flags>` (`*` a favourite, `=` playing, `>` opens a list). Ask again while `loading` |
| `inet pick <0\|1> <i>` | `play` (list 1: that station plays), `list` (list 0: its stations are looked up into list 1), `err` |
| `inet fav <i>` | `on` / `off`: list 1's row in or out of the favourites |
| `inet favnow` | the same for the station playing |
| `inet last` | `play`: the last station played; `err none` |
| `inet stop` | `ok`: back to the music |
| `inet state` | `<on 0\|1> <favourite 0\|1> <off\|connecting\|playing\|again\|failed>\t<station>\t<its song>\t<why it failed>\t<the last station>` |

While a station plays, `np` gives `-1 -1` for the times and `<station> - <its song>` (no song: `Internet radio -
<station>`; while it connects or after it failed, the station after `Connecting ·` / `Reconnecting ·` / `Station not
answering ·`). Its logo goes on the wheel and the phone like an album's cover (PNG and JPEG).

Formats: MP3, AAC / HE-AAC, Ogg Vorbis / Opus, FLAC, and HLS (MPEG-TS or plain AAC pieces; not encrypted or fMP4),
through `.m3u` / `.pls` playlists and up to 5 redirects. HTTPS checks certificates (Mozilla's roots). Song titles come
from ICY metadata (Latin-1 is turned into UTF-8; titles without a letter are dropped) and from HLS / ID3 tags.

## Cover art on the FruityMusic card

The FruityMusic card shows the game texture `audio_mix_the_vault`. FruityMusic paints each track's cover into that texture
(BC7, 256x256), so the card and the radio wheel show the same picture. There is no file involved.
