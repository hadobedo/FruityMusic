#!/bin/sh
# media.sh - the fake stations' sound (tests/inet/test.c): a 440 Hz tone, 6 s, as MP3, AAC (ADTS), HE-AAC, Ogg Opus and
# FLAC, and as HLS pieces (MPEG-TS with AAC, 2 s each). Needs ffmpeg on this machine (WSL: apt install ffmpeg).
set -e
O=build/inet_media; mkdir -p $O
T="-f lavfi -i sine=frequency=440:sample_rate=44100:duration=6 -ac 2"
[ -f $O/tone.mp3 ] || ffmpeg -loglevel error -y $T -c:a libmp3lame -b:a 128k $O/tone.mp3
[ -f $O/tone.aac ] || ffmpeg -loglevel error -y $T -c:a aac -b:a 128k -f adts $O/tone.aac
[ -f $O/tone.ogg ] || ffmpeg -loglevel error -y -f lavfi -i sine=frequency=440:sample_rate=48000:duration=6 -ac 1 -c:a libopus -b:a 48k $O/tone.ogg
[ -f $O/tone.flac ] || ffmpeg -loglevel error -y $T -c:a flac $O/tone.flac
if [ ! -f $O/hls/p5.ts ]; then
    mkdir -p $O/hls
    ffmpeg -loglevel error -y -f lavfi -i sine=frequency=440:sample_rate=48000:duration=12 -ac 2 -c:a aac -b:a 96k \
        -f hls -hls_time 2 -hls_segment_filename "$O/hls/p%d.ts" -hls_list_size 0 $O/hls/all.m3u8
fi
ls $O $O/hls | tr '\n' ' '; echo
