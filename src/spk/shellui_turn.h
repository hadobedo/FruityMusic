// shellui_turn.h - one load into SceShellUI at a time. Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
// audiod (FruitBasket) and FruityMusic's radio can both start the speaker service in the PS5's home screen. Doing it at
// the same moment, as when GTA closed, left the home screen frozen for good. Whoever holds this port has the turn; it is
// let go by itself if the holder dies. The same file is in both repos: keep the port the same.
#pragma once
#include <string.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#ifndef SHELLUI_TURN_PORT
#define SHELLUI_TURN_PORT 9123   // UDP, 127.0.0.1
#endif
static inline int shellui_turn_take(void) {   // >= 0: ours, until shellui_turn_leave; -1: somebody else's
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) return -1;
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET; a.sin_port = htons(SHELLUI_TURN_PORT); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(s, (struct sockaddr *)&a, sizeof a)) { close(s); return -1; }
    return s;
}
static inline void shellui_turn_leave(int turn) { if (turn >= 0) close(turn); }
