// player_stubs.c - the game, the speaker service, haptics, covers and the station library, as no-ops, for the offline
// player test (tests/player.c). Untyped on purpose: this file does not include their headers, so it keeps linking when
// they change. Only functions returning an integer or pointer (0 / NULL) belong here; game_age returns a double.
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
char g_skip[8];
double game_age() { return -1; }
#define S(f) long f() { return 0; }
S(cover_plain) S(cover_publish) S(cover_start) S(cover_stop) S(cover_take) S(cover_track)
S(fb_station_close) S(fb_station_err) S(fb_station_icon) S(fb_station_open) S(fb_station_poll) S(fb_station_song) S(fb_station_state_get)
S(game_alive) S(game_attach) S(game_beat_bpm) S(game_beat_diag) S(game_beat_genre) S(game_car_power) S(game_car_station)
S(game_catwatch) S(game_catwatch_tick) S(game_dance_diag) S(game_dancewatch) S(game_dancewatch_tick) S(game_follow)
S(game_foot_adopt) S(game_foot_mix) S(game_parked) S(game_parked_arm) S(game_parked_drop) S(game_parked_same) S(game_foot_mix_restore) S(game_foot_radio) S(game_icon_cache_tick) S(game_icon_load)
S(game_icon_stat) S(game_media) S(game_media_set) S(game_mute_hook) S(game_mute_list_addr) S(game_native) S(game_overall_set)
S(game_peek) S(game_pid) S(game_prearm) S(game_radio_ready) S(game_restore) S(game_station_art) S(game_station_name)
S(game_station_now) S(game_stations) S(game_station_set) S(game_track_diag) S(game_tune) S(game_tuned) S(game_tune_diag)
S(game_tune_tick) S(game_wheel_open) S(game_wheel_station)
S(haptics_active) S(haptics_flush) S(haptics_lead) S(haptics_port_text) S(haptics_rec) S(haptics_set) S(haptics_start) S(haptics_stats)
S(haptics_sync) S(haptics_feel) S(haptics_feel_ms) S(haptics_tick) S(haptics_tv_delay) S(haptics_vehicle)
S(kwrap_enable)
S(pt_active) S(pt_autolevel) S(pt_buffered) S(pt_dump) S(pt_flush) S(pt_gain) S(pt_game_paused) S(pt_in_vehicle) S(pt_levels)
S(pt_keep) S(pt_mute_list) S(pt_only) S(pt_ours) S(pt_pause) S(pt_pcap) S(pt_push) S(pt_radio_on) S(pt_read_pos) S(pt_start) S(pt_watch)
S(spk_capture) S(spk_carlead) S(spk_gamepath) S(spk_connected) S(spk_flush) S(spk_hold) S(spk_mode) S(spk_ourlead) S(spk_padvol) S(spk_prepare)
S(spk_set) S(spk_start) S(spk_stop) S(spk_upgrade) S(spk_version)
